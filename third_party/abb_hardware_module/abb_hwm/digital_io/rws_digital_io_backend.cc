#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_digital_io_backend.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/time/clock.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread_options.h"
#include "intrinsic/util/thread/thread_utils.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"

namespace abb_hardware_module {

namespace {

intrinsic::ThreadOptions WorkerThreadOptions() {
  return intrinsic::ThreadOptions()
      .SetName("ABB_RWS_DigitalIo")
      .SetNormalPriorityAndScheduler();
}

}  // namespace

RwsDigitalIoBackend::~RwsDigitalIoBackend() {
  if (absl::Status status = Stop(); !status.ok()) {
    LOG(ERROR) << "Failed to stop digital IO over RWS: " << status;
  }
}

absl::Status RwsDigitalIoBackend::PrepareController(
    const DigitalIoSignals& signals) {
  // The module has checked that the signals exist and that the outputs can be
  // written remotely (ValidateDigitalIoSignals). Nothing to prepare on the
  // controller.
  signals_ = signals;
  signal_indices_.clear();
  for (size_t i = 0; i < signals_.inputs.size(); ++i) {
    signal_indices_[signals_.inputs[i]] = {.is_output = false, .index = i};
  }
  for (size_t i = 0; i < signals_.outputs.size(); ++i) {
    signal_indices_[signals_.outputs[i]] = {.is_output = true, .index = i};
  }
  return absl::OkStatus();
}

absl::Status RwsDigitalIoBackend::Start() {
  if (worker_thread_.joinable()) {
    return absl::OkStatus();
  }
  applied_outputs_ = std::nullopt;
  state_ = DigitalIoState();
  INTR_ASSIGN_OR_RETURN(
      worker_thread_,
      intrinsic::CreateThread(WorkerThreadOptions(),
                              [this](intrinsic::StopToken stop_token) {
                                while (!stop_token.stop_requested()) {
                                  RunOnce();
                                }
                              }));
  return absl::OkStatus();
}

absl::Status RwsDigitalIoBackend::Stop() {
  if (worker_thread_.joinable()) {
    worker_thread_.request_stop();
    worker_thread_.join();
  }
  // The worker has finished, so its state can be used here.
  Disconnect();
  PublishState();
  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus RwsDigitalIoBackend::ReadInputs(
    DigitalIoState& state) {
  DigitalIoState* latest = nullptr;
  states_.GetActiveBuffer(&latest);
  state = *latest;
  return intrinsic::icon::OkStatus();
}

intrinsic::icon::RealtimeStatus RwsDigitalIoBackend::WriteOutputs(
    const DigitalOutputCommand& cmd) {
  CommandSlot* slot = commands_.GetFreeBuffer();
  slot->command = cmd;
  slot->valid = true;
  commands_.CommitFreeBuffer();
  return intrinsic::icon::OkStatus();
}

void RwsDigitalIoBackend::RunOnce() {
  absl::Status status = api_ == nullptr ? Connect() : Exchange();
  if (!status.ok()) {
    LOG(WARNING) << "Digital IO over RWS failed, retrying in "
                 << options_.retry_delay << ": " << status;
    Disconnect();
    PublishState();
    absl::SleepFor(options_.retry_delay);
    return;
  }
  PublishState();
}

absl::Status RwsDigitalIoBackend::Connect() {
  INTR_ASSIGN_OR_RETURN(api_, connect_());
  std::vector<std::string> names = signals_.inputs;
  names.insert(names.end(), signals_.outputs.begin(), signals_.outputs.end());
  INTR_RETURN_IF_ERROR(api_->Subscribe(names));
  // Read the values after subscribing, so that no change is missed.
  INTR_RETURN_IF_ERROR(ReadAllSignals());
  LOG(INFO) << "Digital IO over RWS connected.";
  return absl::OkStatus();
}

absl::Status RwsDigitalIoBackend::ReadAllSignals() {
  for (size_t i = 0; i < signals_.inputs.size(); ++i) {
    INTR_ASSIGN_OR_RETURN(state_.inputs[i],
                          api_->GetSignal(signals_.inputs[i]));
  }
  for (size_t i = 0; i < signals_.outputs.size(); ++i) {
    INTR_ASSIGN_OR_RETURN(state_.output_actual[i],
                          api_->GetSignal(signals_.outputs[i]));
  }
  state_.inputs_valid = true;
  state_.outputs_valid = true;
  last_full_read_ = absl::Now();
  return absl::OkStatus();
}

absl::Status RwsDigitalIoBackend::Exchange() {
  INTR_RETURN_IF_ERROR(WriteChangedOutputs());
  INTR_ASSIGN_OR_RETURN(std::vector<RwsSignalEvent> events,
                        api_->WaitForEvents(options_.command_poll_interval));
  for (const RwsSignalEvent& event : events) {
    auto it = signal_indices_.find(event.name);
    if (it == signal_indices_.end()) {
      continue;
    }
    const SignalIndex& signal = it->second;
    if (signal.is_output) {
      state_.output_actual[signal.index] = event.value;
    } else {
      state_.inputs[signal.index] = event.value;
    }
  }
  // Events are the fast path; this catches any event that was lost.
  if (absl::Now() - last_full_read_ >= options_.full_read_interval) {
    INTR_RETURN_IF_ERROR(ReadAllSignals());
  }
  return absl::OkStatus();
}

absl::Status RwsDigitalIoBackend::WriteChangedOutputs() {
  CommandSlot* slot = nullptr;
  commands_.GetActiveBuffer(&slot);
  if (!slot->valid) {
    return absl::OkStatus();
  }
  const DigitalOutputCommand& command = slot->command;
  if (!applied_outputs_.has_value()) {
    // Baseline: the outputs keep their values until the command changes.
    applied_outputs_ = command.value;
    state_.applied_generation = command.generation;
    return absl::OkStatus();
  }
  if (command.generation == state_.applied_generation) {
    return absl::OkStatus();
  }
  for (size_t i = 0; i < signals_.outputs.size(); ++i) {
    if (command.value[i] == (*applied_outputs_)[i]) {
      continue;
    }
    INTR_RETURN_IF_ERROR(
        api_->SetSignal(signals_.outputs[i], command.value[i]));
    (*applied_outputs_)[i] = command.value[i];
  }
  state_.applied_generation = command.generation;
  return absl::OkStatus();
}

void RwsDigitalIoBackend::Disconnect() {
  // Deletes the subscription and ends the session.
  api_.reset();
  state_.inputs_valid = false;
  state_.outputs_valid = false;
}

void RwsDigitalIoBackend::PublishState() {
  *states_.GetFreeBuffer() = state_;
  states_.CommitFreeBuffer();
}

}  // namespace abb_hardware_module
