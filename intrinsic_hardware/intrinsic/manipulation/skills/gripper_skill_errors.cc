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

#include "intrinsic/manipulation/skills/gripper_skill_errors.h"

#include <cstdint>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "intrinsic/util/status/status_builder.h"

namespace intrinsic::skills {
namespace {

// `HealthStateMachine::IsEnabled()` rejects commands on a disabled gripper with
// `FAILED_PRECONDITION: "<resource> is not enabled (current operational state
// = ...)".` Gripper services also use `FAILED_PRECONDITION` for other faults,
// e.g. `PinchGripperServer`'s `"Gripper has not been initialized!"` or the EOAT
// service's `"No ADIO part has been configured."`, which stay on
// `kGripperServiceErrorCode`.
constexpr absl::string_view kNotEnabledMessageFragment = "is not enabled";

// `GPIOClient::WriteInternal` wraps stream transport failures and an `ABORTED`
// session status (e.g. ICON not enabled) into `INTERNAL` statuses whose
// messages name "GPIO"; the EOAT gripper services pass them through. Every
// other status of the GPIO server is forwarded verbatim: `NOT_FOUND` for
// unknown signals (handled below), `PERMISSION_DENIED` for signals claimed by
// another session, `INVALID_ARGUMENT` for a value of the wrong type, the OPC UA
// server's `INTERNAL` write failures. Those are deliberately left on
// `kGripperServiceErrorCode`: none of the specific codes fits a configuration
// or contention problem, and matching the GPIO backends' message texts would
// not be robust. The user message carries the server's text.
// TODO(b/559844222): Classify by the ExtendedStatus codes the gripper services
// attach (PRs #58961, #58963) instead of message fragments.
constexpr absl::string_view kGpioMessageFragment = "GPIO";

// In simulation (`gazebo/plugins/gpio/gpio_service.cc`), an unknown signal
// aborts the write stream with `"Write signals failed with error NOT_FOUND:
// Signals [...] not found writable among N plugin(s)..."`, which
// `GPIOClient::WriteInternal` wraps into an `INTERNAL` status.
constexpr absl::string_view kSignalsNotFoundWritableMessageFragment =
    "not found writable";

}  // namespace

uint32_t GripperServiceErrorCode(const absl::Status& status) {
  switch (status.code()) {
    case absl::StatusCode::kFailedPrecondition:
      return absl::StrContains(status.message(), kNotEnabledMessageFragment)
                 ? kGripperNotEnabledErrorCode
                 : kGripperServiceErrorCode;
    case absl::StatusCode::kUnavailable:
    case absl::StatusCode::kDeadlineExceeded:
      return kGripperServiceUnreachableErrorCode;
    default:
      return kGripperServiceErrorCode;
  }
}

uint32_t GpioGripperServiceErrorCode(const absl::Status& status) {
  switch (status.code()) {
    case absl::StatusCode::kInternal:
      if (absl::StrContains(status.message(), kGpioMessageFragment)) {
        return absl::StrContains(status.message(),
                                 kSignalsNotFoundWritableMessageFragment)
                   ? kGripperIoSignalsNotFoundErrorCode
                   : kGripperIoWriteFailedErrorCode;
      }
      return kGripperServiceErrorCode;
    case absl::StatusCode::kNotFound:
      // The hardware GPIO service passes NOT_FOUND through for signal names it
      // does not know, e.g. "Signal `x` was not found." (ICON).
      return kGripperIoSignalsNotFoundErrorCode;
    default:
      return GripperServiceErrorCode(status);
  }
}

absl::Status GripperServiceError(uint32_t code, absl::string_view what,
                                 const absl::Status& status) {
  std::string user_message =
      absl::StrCat(what, " (", absl::StatusCodeToString(status.code()), ")");
  if (!status.message().empty()) {
    absl::StrAppend(&user_message, ": ", status.message());
  }
  return StatusBuilder("", code,
                       {.user_message = std::move(user_message),
                        .debug_message = status.ToString(),
                        .generic_code = status.code()});
}

}  // namespace intrinsic::skills
