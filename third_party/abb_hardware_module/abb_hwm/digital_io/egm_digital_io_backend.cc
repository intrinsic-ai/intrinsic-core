#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_digital_io_backend.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/status/status_macros.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_elog.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/rapid/egm_io_rapid_modules.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

namespace {

constexpr absl::string_view kRapidTask = "T_ROB1";
constexpr absl::string_view kIoModuleSymbolPath = "/RAPID/T_ROB1/TRobEgmIo/";
constexpr absl::string_view kIoVersionSymbolPath =
    "/RAPID/T_ROB1/TRobEgmIo/EGM_IO_VERSION";
constexpr absl::string_view kPatchVersionSymbolPath =
    "/RAPID/T_ROB1/TRobEGM/EGM_PATCH_VERSION";

// Deviceless digital input written by EGM from RAPIDtoRobot.digVal.
constexpr absl::string_view kTriggerSignal = "EGM_IO_TRIG";

struct RapidModule {
  absl::string_view name;
  absl::string_view text;
};

// TRobEGM uses TRobEgmIo, so TRobEgmIo is loaded first.
constexpr RapidModule kRapidModules[] = {
    {.name = "TRobEgmIo", .text = kTRobEgmIoModule},
    {.name = "TRobEGM", .text = kTRobEgmModule},
};

// Returns true if the RAPID string constant at `symbol_path` is
// kEgmIoRapidVersion. False if it differs or cannot be read, e.g. because the
// module is not loaded.
bool HasExpectedVersion(RwsClient& rws_client, absl::string_view symbol_path) {
  absl::StatusOr<std::string> version = rws_client.GetSymbolValue(symbol_path);
  return version.ok() &&
         *version == absl::StrCat("\"", kEgmIoRapidVersion, "\"");
}

absl::StatusOr<int> LatestElogSequenceNumber(RwsClient& rws_client) {
  INTR_ASSIGN_OR_RETURN(
      std::vector<AbbEventLogEntry> entries,
      rws_client.GetElogs(AbbEventLogEntry::Level::INFO));
  int latest = 0;
  for (const AbbEventLogEntry& entry : entries) {
    latest = std::max(latest, entry.sequence_number);
  }
  return latest;
}

// Returns a RAPID string array literal with kMaxDigitalSignals elements: the
// names, then empty strings.
std::string RapidNameArray(const std::vector<std::string>& names) {
  std::vector<std::string> elements(kMaxDigitalSignals, "\"\"");
  for (size_t i = 0; i < names.size(); ++i) {
    elements[i] = absl::StrCat("\"", names[i], "\"");
  }
  return absl::StrCat("[", absl::StrJoin(elements, ","), "]");
}

}  // namespace

absl::Status EgmDigitalIoBackend::PrepareController(
    const DigitalIoSignals& signals) {
  if (rws_client_ == nullptr) {
    return absl::FailedPreconditionError(
        "Digital IO over EGM needs an RWS connection.");
  }
  // The module has checked the configured signals (ValidateDigitalIoSignals).
  INTR_ASSIGN_OR_RETURN(
      RwsSignalInfo trigger, rws_client_->GetSignalInfo(kTriggerSignal),
      _.SetCode(absl::StatusCode::kFailedPrecondition).SetPrepend()
          << "Digital IO over EGM requires the digital input " << kTriggerSignal
          << " on the controller, see the README: ");
  if (trigger.type != "DI" || !trigger.device.empty() ||
      trigger.access_level != "All") {
    return absl::FailedPreconditionError(absl::StrCat(
        "Digital IO over EGM requires ", kTriggerSignal,
        " to be a deviceless digital input (DI) with access level All, but it "
        "has type ",
        trigger.type, ", device '", trigger.device, "' and access level ",
        trigger.access_level, "."));
  }

  if (HasExpectedVersion(*rws_client_, kIoVersionSymbolPath) &&
      HasExpectedVersion(*rws_client_, kPatchVersionSymbolPath)) {
    LOG(INFO) << "RAPID modules for digital IO are up to date (version "
              << kEgmIoRapidVersion << ").";
  } else {
    INTR_RETURN_IF_ERROR(LoadRapidModules());
  }
  INTR_RETURN_IF_ERROR(WriteSignalNames(signals));

  num_inputs_ = static_cast<int>(signals.inputs.size());
  num_outputs_ = static_cast<int>(signals.outputs.size());
  return absl::OkStatus();
}

absl::Status EgmDigitalIoBackend::LoadRapidModules() {
  LOG(INFO) << "Loading the RAPID modules for digital IO (version "
            << kEgmIoRapidVersion << ").";
  INTR_ASSIGN_OR_RETURN(int last_elog, LatestElogSequenceNumber(*rws_client_));
  for (const RapidModule& module : kRapidModules) {
    const std::string path = absl::StrCat("$HOME/", module.name, ".mod");
    INTR_RETURN_IF_ERROR(rws_client_->PutFile(path, module.text));
    INTR_RETURN_IF_ERROR(rws_client_->LoadModule(kRapidTask, path));
  }
  // Loading succeeds even if the program has errors, which are reported in the
  // event log. A module with syntax errors is not loaded (the previous one
  // stays), one with semantic errors is.
  INTR_ASSIGN_OR_RETURN(std::vector<AbbEventLogEntry> entries,
                        rws_client_->GetElogs(AbbEventLogEntry::Level::ERROR));
  for (const AbbEventLogEntry& entry : entries) {
    // Codes 4xxxx are RAPID program errors, e.g. 40322 "Load error" or 40160
    // "Errors in RAPID program".
    if (entry.sequence_number > last_elog && entry.code / 10000 == 4) {
      return absl::FailedPreconditionError(
          absl::StrCat("Loading the RAPID modules for digital IO failed: ",
                       entry.code, " ", entry.title, ": ", entry.desc));
    }
  }
  if (!HasExpectedVersion(*rws_client_, kIoVersionSymbolPath) ||
      !HasExpectedVersion(*rws_client_, kPatchVersionSymbolPath)) {
    return absl::InternalError(
        "The RAPID modules for digital IO were loaded, but their version could "
        "not be read back.");
  }
  return absl::OkStatus();
}

absl::Status EgmDigitalIoBackend::WriteSignalNames(
    const DigitalIoSignals& signals) {
  INTR_RETURN_IF_ERROR(
      rws_client_->SetSymbolValue(absl::StrCat(kIoModuleSymbolPath,
                                               "egm_io_di_names"),
                                  RapidNameArray(signals.inputs)));
  INTR_RETURN_IF_ERROR(
      rws_client_->SetSymbolValue(absl::StrCat(kIoModuleSymbolPath,
                                               "egm_io_do_names"),
                                  RapidNameArray(signals.outputs)));
  INTR_RETURN_IF_ERROR(rws_client_->SetSymbolValue(
      absl::StrCat(kIoModuleSymbolPath, "egm_io_n_di"),
      absl::StrCat(signals.inputs.size())));
  INTR_RETURN_IF_ERROR(rws_client_->SetSymbolValue(
      absl::StrCat(kIoModuleSymbolPath, "egm_io_n_do"),
      absl::StrCat(signals.outputs.size())));
  return absl::OkStatus();
}

absl::Status EgmDigitalIoBackend::Start() {
  // The realtime methods reset the handshake on their next call.
  reset_requested_ = true;
  active_ = true;
  return absl::OkStatus();
}

absl::Status EgmDigitalIoBackend::Stop() {
  // Nothing to do on the controller: the RAPID IO loop ends with EGM.
  active_ = false;
  return absl::OkStatus();
}

bool EgmDigitalIoBackend::IsActive() {
  if (!active_) {
    return false;
  }
  if (reset_requested_.exchange(false)) {
    handshake_.Reset(num_inputs_, num_outputs_);
  }
  return true;
}

intrinsic::icon::RealtimeStatus EgmDigitalIoBackend::ReadInputs(
    DigitalIoState& state) {
  if (!IsActive()) {
    state.inputs_valid = false;
    state.outputs_valid = false;
    return intrinsic::icon::OkStatus();
  }
  handshake_.ReadInputs(state);
  return intrinsic::icon::OkStatus();
}

intrinsic::icon::RealtimeStatus EgmDigitalIoBackend::WriteOutputs(
    const DigitalOutputCommand& cmd) {
  // RAPIDtoRobot is only sent while active.
  if (IsActive()) {
    handshake_.WriteOutputs(cmd);
  }
  return intrinsic::icon::OkStatus();
}

}  // namespace abb_hardware_module
