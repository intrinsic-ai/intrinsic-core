#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_signal_check.h"

#include <string>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "intrinsic/util/status/status_macros.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

namespace {

constexpr absl::string_view kRemoteWriteAccessLevel = "All";

absl::Status ValidateSignal(RwsClient& rws_client, absl::string_view name,
                            absl::string_view expected_type,
                            bool require_remote_write) {
  INTR_ASSIGN_OR_RETURN(
      RwsSignalInfo info, rws_client.GetSignalInfo(name),
      _.SetCode(absl::StatusCode::kFailedPrecondition).SetPrepend()
          << "Digital IO signal '" << name
          << "' could not be read from the controller, check that it "
             "exists: ");
  if (info.type != expected_type) {
    return absl::FailedPreconditionError(
        absl::StrCat("Digital IO signal '", name, "' has type ", info.type,
                     " on the controller, but ", expected_type,
                     " is required."));
  }
  if (require_remote_write && info.access_level != kRemoteWriteAccessLevel) {
    return absl::FailedPreconditionError(absl::StrCat(
        "Digital output '", name, "' has access level '", info.access_level,
        "' on the controller, but '", kRemoteWriteAccessLevel,
        "' is required to write it remotely in AUTO mode."));
  }
  return absl::OkStatus();
}

}  // namespace

absl::Status ValidateDigitalIoSignals(RwsClient& rws_client,
                                      const DigitalIoSignals& signals,
                                      bool require_remote_write_outputs) {
  for (const std::string& name : signals.inputs) {
    INTR_RETURN_IF_ERROR(ValidateSignal(rws_client, name, "DI",
                                        /*require_remote_write=*/false));
  }
  for (const std::string& name : signals.outputs) {
    INTR_RETURN_IF_ERROR(ValidateSignal(rws_client, name, "DO",
                                        require_remote_write_outputs));
  }
  return absl::OkStatus();
}

}  // namespace abb_hardware_module
