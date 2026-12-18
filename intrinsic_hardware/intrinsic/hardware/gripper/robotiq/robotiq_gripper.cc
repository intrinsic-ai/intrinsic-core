// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "intrinsic/hardware/gripper/robotiq/robotiq_gripper.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/cleanup/cleanup.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/strings/substitute.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "google/protobuf/util/message_differencer.h"
#include "intrinsic/hardware/gripper/gripper.h"
#include "intrinsic/hardware/gripper/gripper.pb.h"
#include "intrinsic/hardware/gripper/robotiq/hardware_registers.h"
#include "intrinsic/hardware/gripper/service/generic_pinch_gripper_utils.h"
#include "intrinsic/hardware/gripper/service/proto/generic_pinch_gripper_configs.pb.h"
#include "intrinsic/hardware/modbus_tcp/modbus_tcp.h"
#include "intrinsic/platform/pubsub/pubsub.h"
#include "intrinsic/util/cyclic_runner.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::gripper {
namespace {

using ::intrinsic::hardware::ModbusTcp;
using ::intrinsic_proto::gripper::GenericPinchGripperCommunicationConfig;
using ::intrinsic_proto::gripper::PinchGripperStatus;

constexpr absl::Duration kHardwareSmallSleepDuration = absl::Milliseconds(200);

struct WriteAttemptResult {
  absl::Status status;
  bool retryable = true;
};

// Runs `attempt` up to `kMaxNumRegisterReadWriteRetrials` times, sleeping
// briefly between retryable failures. `attempt` is responsible for locking
// `channel_mutex_` only around the individual Modbus operation.
template <typename AttemptFn>
absl::Status WriteWithRetries(AttemptFn&& attempt) {
  absl::Status last_status;
  for (int i = 0; i < kMaxNumRegisterReadWriteRetrials; ++i) {
    const WriteAttemptResult result = attempt();
    if (result.status.ok() || !result.retryable) {
      return result.status;
    }
    last_status = result.status;
    LOG(INFO) << "Write(): register-writing retry #" << i + 1 << "/"
              << kMaxNumRegisterReadWriteRetrials
              << " fails with error message: " << last_status.message();
    if (i < kMaxNumRegisterReadWriteRetrials - 1) {
      // sleep for a small time to give the hardware sometime to finish prior
      // operations, before retrying...
      absl::SleepFor(kHardwareSmallSleepDuration);
    } else {
      LOG(ERROR) << "Write() failed all " << kMaxNumRegisterReadWriteRetrials
                 << " retries.";
    }
  }
  return last_status;
}

}  // namespace

absl::StatusOr<std::unique_ptr<PinchGripperInterface>> RobotiqGripper::Create(
    const std::optional<google::protobuf::Any>& any_config) {
  intrinsic_proto::gripper::GenericPinchGripperConfig config;
  if (any_config.has_value() && !any_config->UnpackTo(&config)) {
    return absl::InvalidArgumentError("Failed to unpack config.");
  }
  INTR_ASSIGN_OR_RETURN(auto comm_interface,
                        CreateCommunicationInterface(config.comm_config()));
  INTR_RETURN_IF_ERROR(ValidateAdditionalConfig(config.additional_config()));
  auto pinch_gripper = std::make_unique<RobotiqGripper>(
      std::move(comm_interface), config.additional_config());
  return std::unique_ptr<PinchGripperInterface>(std::move(pinch_gripper));
}

RobotiqGripper::RobotiqGripper(
    std::unique_ptr<ModbusTcp> comm_interface,
    const intrinsic_proto::gripper::PinchGripperAdditionalConfig&
        additional_config)
    : PinchGripperInterface(),
      comm_interface_(std::move(comm_interface)),
      cyclic_routine_frequency_hz_(
          additional_config.cyclic_routine_frequency_hz()),
      status_topic_(additional_config.status_topic()),
      pub_(pubsub_.CreatePublisher(status_topic_, TopicConfig()).value()) {
  if (additional_config.has_command_topic()) {
    // Set up pubsub listener for commands.
    auto sub_or = pubsub_.CreateSubscription<
        intrinsic_proto::gripper::PinchGripperCommand>(
        additional_config.command_topic(), TopicConfig(),
        [this](const intrinsic_proto::gripper::PinchGripperCommand& message) {
          // Note, we specifically set the deadline in the past as we treat the
          // commands that come here as best effort, and blocking commands
          // should take precedence.
          auto status =
              ExecuteCommand(message, absl::Now() - absl::Seconds(1), false);
          // Errors are dropped.
          if (!status.ok()) {
            LOG_EVERY_N_SEC(ERROR, 10) << "Failed to handle pubsub request:\n"
                                       << message;
          }
        },
        [](absl::string_view packet, absl::Status error) {
          LOG(ERROR) << "Failed to read incoming pubsub command. Error: "
                     << error;
        });
    if (!sub_or.ok()) {
      LOG(ERROR) << "Failed to set up pubsub listener for commands. Will not "
                 << "respond to pubsub commands! Error: " << sub_or.status();
    } else {
      sub_ = std::move(sub_or).value();
    }
  }
}

RobotiqGripper::~RobotiqGripper() { StopCyclicKeepAliveRoutine(); }

absl::StatusOr<std::unique_ptr<ModbusTcp>>
RobotiqGripper::CreateCommunicationInterface(
    const GenericPinchGripperCommunicationConfig& config) {
  return ModbusTcp::Create(config.ip_address(), config.port());
}

absl::Status RobotiqGripper::ValidateAdditionalConfig(
    const intrinsic_proto::gripper::PinchGripperAdditionalConfig&
        additional_config) {
  if (!additional_config.has_cyclic_routine_frequency_hz()) {
    return ::intrinsic::InvalidArgumentErrorBuilder()
           << "Missing cyclic_routine_frequency_hz parameter in the additional "
              "config.";
  } else if (additional_config.cyclic_routine_frequency_hz() <= 0) {
    return ::intrinsic::InvalidArgumentErrorBuilder()
           << "Gripper cyclic routine frequency: "
           << additional_config.cyclic_routine_frequency_hz()
           << " Hz is invalid! It should be > 0 Hz instead.";
  }
  if (!additional_config.has_status_topic()) {
    return ::intrinsic::InvalidArgumentErrorBuilder()
           << "Missing status_topic parameter in the additional config.";
  }
  return absl::OkStatus();
}

absl::Status RobotiqGripper::Configure(
    const intrinsic_proto::gripper::PinchGripperPhysicalConfig& config,
    bool validate_si_position_config, bool validate_si_velocity_config,
    bool validate_si_effort_config) {
  INTR_RETURN_IF_ERROR(CheckConfigValidity(config, validate_si_position_config,
                                           validate_si_velocity_config,
                                           validate_si_effort_config))
      .LogError();
  absl::MutexLock lock(config_mutex_);
  config_ = config;
  return absl::OkStatus();
}

absl::Status RobotiqGripper::Enable() {
  LOG(INFO) << "Enable gripper.";
  return WriteAction(/*set_bits=*/Action::Active, /*clear_bits=*/0);
}

absl::Status RobotiqGripper::Disable() {
  LOG(INFO) << "Disable gripper.";
  return WriteAction(/*set_bits=*/0,
                     /*clear_bits=*/Action::Active | Action::GoTo);
}

absl::Status RobotiqGripper::Reset() {
  LOG(INFO) << "Reset gripper.";
  INTR_RETURN_IF_ERROR(Disable());
  absl::SleepFor(absl::Seconds(1));
  INTR_RETURN_IF_ERROR(Enable());
  absl::SleepFor(absl::Seconds(1));
  absl::MutexLock lock(state_mutex_);
  has_been_reset_ = true;
  reset_signal_sent_ = true;
  return absl::OkStatus();
}

absl::StatusOr<PinchGripperStatus> RobotiqGripper::ExecuteCommand(
    const intrinsic_proto::gripper::PinchGripperCommand& command,
    absl::Time deadline, bool waiting_motion_stopped) {
  {
    absl::MutexLock lock(state_mutex_);
    if (!has_been_reset_) {
      return absl::InternalError(
          "Gripper has not been reset. Reset the gripper before sending "
          "commands.");
    }
  }

  INTR_ASSIGN_OR_RETURN(const HardwareCommandValues hw_values,
                        ConvertCommandToHardwareValues(command));

  uint64_t command_seq = 0;
  bool cyclic_was_running = false;
  {
    absl::MutexLock lock(state_mutex_);
    if (!has_been_reset_) {
      return absl::InternalError(
          "Gripper has not been reset. Reset the gripper before sending "
          "commands.");
    }

    // Regardless of whether we are blocking or not, check whether another
    // blocking call is running, and return an error if so.
    //
    // One could argue that a blocking call with a timeout should wait to try to
    // execute, but it seems like a general anti-pattern if we're issuing
    // multiple commands to a single gripper at once. This can easily be
    // changed if we want to implement waiting behavior.
    if (pending_blocking_command_.has_value()) {
      return absl::ResourceExhaustedError(
          "A blocking command is currently running.");
    }

    command_seq = next_command_seq_++;
    if (waiting_motion_stopped) {
      // Record the single in-flight blocking command so concurrent calls are
      // rejected and GetStatus() can only complete it from a post-write read
      // matching `command_seq`.
      pending_blocking_command_ = PendingBlockingCommand{
          .seq = command_seq,
          .command = command,
          .completed_status = std::nullopt,
      };
    }
    cyclic_was_running = cyclic_keep_alive_routine_running_;
  }

  absl::Cleanup clear_blocking = [this, waiting_motion_stopped]() {
    if (waiting_motion_stopped) {
      absl::MutexLock lock(state_mutex_);
      pending_blocking_command_.reset();
    }
  };

  // Send the received gripper command.
  LOG(INFO) << "Received gripper command:\n" << command;
  INTR_RETURN_IF_ERROR(SendCommand(command, hw_values, command_seq));

  bool cyclic_running = false;
  std::optional<PinchGripperStatus> completed_status;
  absl::Duration lock_duration;
  bool timed_out = false;
  {
    absl::MutexLock lock(state_mutex_);
    cyclic_running = cyclic_was_running || cyclic_keep_alive_routine_running_;
    if (waiting_motion_stopped && cyclic_running) {
      // Wait for the execution to terminate (i.e. GetStatus() observing a
      // post-write status matching `command_seq` and `position_echo`) or for a
      // time-out.
      const absl::Time start = absl::Now();
      const auto is_done =
          [this]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(state_mutex_) {
            return pending_blocking_command_->completed_status.has_value() ||
                   !cyclic_keep_alive_routine_running_;
          };
      const bool signaled =
          state_mutex_.AwaitWithDeadline(absl::Condition(&is_done), deadline);
      lock_duration = absl::Now() - start;
      if (pending_blocking_command_->completed_status.has_value()) {
        completed_status =
            std::move(pending_blocking_command_->completed_status);
      } else if (!signaled) {
        timed_out = true;
      }
      pending_blocking_command_.reset();
      std::move(clear_blocking).Cancel();
    }
  }

  if (waiting_motion_stopped && cyclic_running) {
    if (completed_status.has_value()) {
      LOG(INFO)
          << "Returning from RobotiqGripper::ExecuteCommand() on `command`:\n"
          << command << "\n with `status`:\n"
          << *completed_status;
      return *completed_status;
    }
    if (timed_out) {
      return absl::DeadlineExceededError(absl::Substitute(
          "Failed to execute gripper command within deadline. Tried for $0 ms.",
          absl::ToDoubleMilliseconds(lock_duration)));
    }
    return absl::UnavailableError(
        "Gripper cyclic keep-alive routine stopped while executing command.");
  }

  LOG(INFO) << "waiting_motion_stopped = " << waiting_motion_stopped;
  LOG(INFO) << "cyclic_keep_alive_routine_running_ = " << cyclic_running;
  INTR_ASSIGN_OR_RETURN(PinchGripperStatus pinch_gripper_status, GetStatus());
  LOG(INFO) << "Returning from RobotiqGripper::ExecuteCommand() after calling "
               "GetStatus() with return value:\n"
            << pinch_gripper_status;
  return pinch_gripper_status;
}

absl::StatusOr<RobotiqGripper::HardwareCommandValues>
RobotiqGripper::ConvertCommandToHardwareValues(
    const intrinsic_proto::gripper::PinchGripperCommand& command) {
  HardwareCommandValues values;
  if (!(command.has_position() || command.has_position_percentage() ||
        command.has_velocity() || command.has_velocity_percentage() ||
        command.has_effort() || command.has_effort_percentage())) {
    return values;
  }

  absl::MutexLock lock(config_mutex_);
  // Converting position command either from SI units or percentage
  // to hardware values:
  if (command.has_position()) {
    INTR_ASSIGN_OR_RETURN(
        const int64_t hw_position,
        ConvertSiToHardwareValue(command.position(), config_.position()));
    values.position = static_cast<uint8_t>(hw_position);
  } else if (command.has_position_percentage()) {
    INTR_ASSIGN_OR_RETURN(
        const int64_t hw_position,
        ConvertPercentageToHardwareValue(command.position_percentage(),
                                         config_.position()));
    values.position = static_cast<uint8_t>(hw_position);
  }

  // Converting velocity command either from SI units or percentage
  // to hardware values:
  if (command.has_velocity()) {
    INTR_ASSIGN_OR_RETURN(
        const int64_t hw_speed,
        ConvertSiToHardwareValue(command.velocity(), config_.velocity()));
    values.speed = static_cast<uint8_t>(hw_speed);
  } else if (command.has_velocity_percentage()) {
    INTR_ASSIGN_OR_RETURN(
        const int64_t hw_speed,
        ConvertPercentageToHardwareValue(command.velocity_percentage(),
                                         config_.velocity()));
    values.speed = static_cast<uint8_t>(hw_speed);
  }

  // Converting effort command either from SI units or percentage
  // to hardware values:
  if (command.has_effort()) {
    INTR_ASSIGN_OR_RETURN(
        const int64_t hw_force,
        ConvertSiToHardwareValue(command.effort(), config_.effort()));
    values.force = static_cast<uint8_t>(hw_force);
  } else if (command.has_effort_percentage()) {
    INTR_ASSIGN_OR_RETURN(const int64_t hw_force,
                          ConvertPercentageToHardwareValue(
                              command.effort_percentage(), config_.effort()));
    values.force = static_cast<uint8_t>(hw_force);
  }
  return values;
}

absl::Status RobotiqGripper::SendCommand(
    const intrinsic_proto::gripper::PinchGripperCommand& command,
    const HardwareCommandValues& hw_values, const uint64_t command_seq) {
  VLOG(1) << "Sending gripper command:\n" << command;
  return WriteWithRetries([&]() -> WriteAttemptResult {
    absl::MutexLock lock(channel_mutex_);
    if (comm_interface_ == nullptr) {
      return {.status = absl::UnavailableError("Invalid interface."),
              .retryable = false};
    }
    if ((command_.action & Action::Active) == 0) {
      return {.status = absl::FailedPreconditionError(
                  "Gripper is not enabled; cannot execute command."),
              .retryable = false};
    }
    if (command_seq < latest_staged_command_seq_) {
      // A newer command has already superseded this one (e.g. a concurrent
      // non-blocking command arrived after this one was queued).
      return {.status = absl::OkStatus(), .retryable = false};
    }
    latest_staged_command_seq_ = command_seq;

    CommandRegisters staged = command_;
    if (hw_values.position.has_value()) {
      staged.position = *hw_values.position;
    }
    if (hw_values.speed.has_value()) {
      staged.speed = *hw_values.speed;
    }
    if (hw_values.force.has_value()) {
      staged.force = *hw_values.force;
    }
    staged.action |= Action::GoTo;

    const absl::Status write_status = comm_interface_->write(staged.raw);
    if (write_status.ok()) {
      command_ = staged;
      written_command_ = WrittenCommand{
          .seq = command_seq,
          .command_id = command.command_id(),
          .position = staged.position,
      };
    }
    return {.status = write_status, .retryable = true};
  });
}

absl::Status RobotiqGripper::WriteAction(const uint8_t set_bits,
                                         const uint8_t clear_bits) {
  return WriteWithRetries([&]() -> WriteAttemptResult {
    absl::MutexLock lock(channel_mutex_);
    if (comm_interface_ == nullptr) {
      return {.status = absl::UnavailableError("Invalid interface."),
              .retryable = false};
    }
    CommandRegisters staged = command_;
    staged.action = static_cast<uint8_t>((staged.action | set_bits) &
                                         static_cast<uint8_t>(~clear_bits));
    const absl::Status write_status = comm_interface_->write(staged.raw);
    if (write_status.ok()) {
      command_ = staged;
      if ((staged.action & Action::GoTo) == 0) {
        written_command_.reset();
      }
    }
    return {.status = write_status, .retryable = true};
  });
}

absl::Status RobotiqGripper::ResendLastCommand() {
  return WriteWithRetries([&]() -> WriteAttemptResult {
    absl::MutexLock lock(channel_mutex_);
    if (comm_interface_ == nullptr) {
      return {.status = absl::UnavailableError("Invalid interface."),
              .retryable = false};
    }
    constexpr uint8_t kActiveGoTo = Action::Active | Action::GoTo;
    if (!written_command_.has_value() ||
        (command_.action & kActiveGoTo) != kActiveGoTo) {
      return {.status = absl::OkStatus(), .retryable = false};
    }
    return {.status = comm_interface_->write(command_.raw), .retryable = true};
  });
}

absl::Status RobotiqGripper::RunCyclicKeepAliveRoutine() {
  PinchGripperStatus gripper_status;
  PinchGripperStatus last_gripper_status;

  // Query and publish the gripper status at `rate` Hz.
  absl::Status receive_status;
  LOG(INFO) << "Publishing status to topic: " << status_topic_;
  LOG(INFO) << "Starting the CyclicRunner for periodically sending a command "
               "to the gripper at cyclic_routine_frequency_hz="
            << cyclic_routine_frequency_hz_ << " Hz.";
  {
    absl::MutexLock lock(state_mutex_);
    cyclic_keep_alive_routine_running_ = true;
  }
  absl::Cleanup clear_running = [this]() {
    absl::MutexLock lock(state_mutex_);
    cyclic_keep_alive_routine_running_ = false;
  };

  if (auto status = cyclic_publisher_.Start(
          [this, &receive_status, &gripper_status, &last_gripper_status]() {
            // Get gripper status message.
            auto temp_status_or = GetStatus();
            if (!temp_status_or.ok()) {
              LOG(ERROR)
                  << "Failed to get status from gripper, with error message: "
                  << temp_status_or.status().message();
              receive_status = temp_status_or.status();
            } else {
              gripper_status = temp_status_or.value();

              // If publishing fails for any reason, stop publishing and quit.
              receive_status = pub_.Publish(gripper_status);
              if (!receive_status.ok()) {
                LOG(ERROR) << absl::StrFormat(
                    "Failed to publish on topic: '%s', with error message: "
                    "'%s'",
                    status_topic_, receive_status.message());
              }
              if (!google::protobuf::util::MessageDifferencer::Equals(
                      gripper_status, last_gripper_status)) {
                LOG(INFO) << "Published gripper status message:\n"
                          << gripper_status;
                last_gripper_status = gripper_status;
              }

              // Re-sending the last command to keep the connection alive.
              if (gripper_status.gripper_enabled()) {
                if (const absl::Status resend_status = ResendLastCommand();
                    !resend_status.ok()) {
                  LOG(ERROR) << "Error sending the last gripper command: "
                             << resend_status.message();
                }
              }
            }
          },
          absl::Milliseconds(1000.0 / cyclic_routine_frequency_hz_));
      !status.ok()) {
    LOG(ERROR) << "cyclic_publisher.Start() returns with error: "
               << status.message();
  }
  return receive_status;
}

void RobotiqGripper::StopCyclicKeepAliveRoutine() { cyclic_publisher_.Quit(); }

absl::StatusOr<PinchGripperStatus> RobotiqGripper::GetStatus() {
  PinchGripperStatus status;
  std::vector<uint16_t> data;
  std::optional<WrittenCommand> written_command;
  for (int i = 0; i < kMaxNumRegisterReadWriteRetrials; i++) {
    absl::StatusOr<std::vector<uint16_t>> read_status_or;
    {
      absl::MutexLock lock(channel_mutex_);
      if (comm_interface_ == nullptr) {
        return absl::UnavailableError("Invalid interface.");
      }
      // Snapshot `written_command_` under the same lock as `read()` so we know
      // this read started strictly after that command's Modbus write succeeded.
      written_command = written_command_;
      read_status_or = comm_interface_->read(kStatusDataLength);
    }
    if (read_status_or.ok()) {
      data = *std::move(read_status_or);
      break;
    } else {
      LOG(INFO) << "GetStatus(): register-reading retry #" << i + 1 << "/"
                << kMaxNumRegisterReadWriteRetrials
                << " fails with error message: "
                << read_status_or.status().message();
      if (i < kMaxNumRegisterReadWriteRetrials - 1) {
        // sleep for a small time to give the hardware sometime to finish prior
        // operations, before retrying...
        absl::SleepFor(kHardwareSmallSleepDuration);
      } else {
        LOG(ERROR) << "GetStatus() failed all "
                   << kMaxNumRegisterReadWriteRetrials << " retries.";
        return read_status_or.status();
      }
    }
  }

  StatusRegisters read_raw_status = {{0, 0, 0}};
  for (size_t i = 0; i < kStatusDataLength; i++) {
    read_raw_status.raw[i] = data[i];
  }

  {
    absl::MutexLock lock(config_mutex_);
    status.set_position(
        PositionFromHardwareValue(config_, read_raw_status.position));
    status.set_position_requested(
        PositionFromHardwareValue(config_, read_raw_status.position_echo));
  }

  // TODO(williambaker): status.set_faults(read_raw_status.faults);
  // TODO(williambaker): status.set_effort(read_raw_status.current);
  const bool in_motion = robotiq::InMotion(read_raw_status.status);
  const bool position_reached =
      robotiq::PositionReached(read_raw_status.status);
  const bool activation_complete =
      robotiq::IsActivationComplete(read_raw_status.status);
  const bool gripper_enabled =
      robotiq::IsGripperEnabled(read_raw_status.status);
  const bool object_detected = robotiq::ObjectDetected(read_raw_status.status);
  status.set_in_motion(in_motion);
  status.set_position_reached(position_reached);
  status.set_gripper_enabled(gripper_enabled);
  status.set_object_detected(object_detected);
  const bool position_echo_matches =
      written_command.has_value() &&
      written_command->position == read_raw_status.position_echo;
  if (position_echo_matches) {
    status.set_command_id(written_command->command_id);
  }

  if (read_raw_status.faults != 0) {
    LOG_EVERY_N_SEC(ERROR, 1)
        << absl::StrCat("Gripper is faulted, reason : 0x",
                        absl::Hex(read_raw_status.faults, absl::kZeroPad2));
  }

  const std::string status_string = absl::StrCat(
      "status: 0x", absl::Hex(read_raw_status.status, absl::kZeroPad2),
      ", actual position: ", status.position(),
      ", requested position: ", status.position_requested(),
      ", reached: ", status.position_reached(),
      ", in_motion: ", status.in_motion(),
      ", enabled: ", status.gripper_enabled());
  VLOG(1) << "RobotiqGripper::GetStatus(): " << status_string;

  bool need_reset = false;
  std::optional<intrinsic_proto::gripper::PinchGripperCommand>
      completed_command_for_log;
  {
    absl::MutexLock lock(state_mutex_);
    if (read_raw_status.faults != 0) {
      has_been_reset_ = false;
      if ((read_raw_status.faults == 0x05 || read_raw_status.faults == 0x50) &&
          !reset_signal_sent_) {
        // 0x05: gripper fault requiring reset.
        // 0x50: controller fault requiring reset.
        need_reset = true;
        reset_signal_sent_ = true;
      }
    } else if (gripper_enabled) {
      // Gripper is activated and initialized.
      has_been_reset_ = true;
      reset_signal_sent_ = false;
    }

    if (pending_blocking_command_.has_value() &&
        !pending_blocking_command_->completed_status.has_value() &&
        position_echo_matches &&
        written_command->seq == pending_blocking_command_->seq &&
        read_raw_status.faults == 0 && gripper_enabled && activation_complete &&
        !in_motion) {
      pending_blocking_command_->completed_status = status;
      completed_command_for_log = pending_blocking_command_->command;
    }
  }

  if (completed_command_for_log.has_value()) {
    LOG(INFO) << "RobotiqGripper::GetStatus(): active command completed "
                 "(seq="
              << written_command->seq << "), with `command`:\n"
              << *completed_command_for_log << "\n `status`:\n"
              << status << "\n `status_string`:\n"
              << status_string;
  }

  if (need_reset) {
    LOG(ERROR) << "Gripper is faulted and requires a reset";
    if (const absl::Status reset_status = Reset(); !reset_status.ok()) {
      absl::MutexLock lock(state_mutex_);
      reset_signal_sent_ = false;
      return reset_status;
    }
  }

  return status;
}

}  // namespace intrinsic::gripper
