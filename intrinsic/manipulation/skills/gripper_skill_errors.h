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

#ifndef INTRINSIC_MANIPULATION_SKILLS_GRIPPER_SKILL_ERRORS_H_
#define INTRINSIC_MANIPULATION_SKILLS_GRIPPER_SKILL_ERRORS_H_

#include <cstdint>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"

namespace intrinsic::skills {

// Error codes shared by the C++ gripper skills (control_adaptive_pinch_gripper,
// control_suction_gripper, enable_gripper), mirrored for the Python
// control_pinch_gripper skill in control_pinch_gripper_error_codes.py. Each
// skill declares the subset it can raise in its manifest.
//
// The skill parameters are invalid.
inline constexpr uint32_t kParameterizationErrorCode = 10200;
// Fallback for failures of the gripper service that match no specific code.
inline constexpr uint32_t kGripperServiceErrorCode = 10300;
// The gripper service refused the command because the gripper is not enabled.
inline constexpr uint32_t kGripperNotEnabledErrorCode = 10301;
// The gripper service failed to write its I/O (GPIO) signals.
inline constexpr uint32_t kGripperIoWriteFailedErrorCode = 10302;
// The GPIO service does not know the gripper's I/O signals.
inline constexpr uint32_t kGripperIoSignalsNotFoundErrorCode = 10303;
// The gripper service cannot be reached.
inline constexpr uint32_t kGripperServiceUnreachableErrorCode = 10304;

// Maps a failed RPC of any gripper service to the most specific shared error
// code: `kGripperNotEnabledErrorCode`, `kGripperServiceUnreachableErrorCode`,
// or `kGripperServiceErrorCode` for statuses that match no specific code.
// Classifies by gRPC status code first and by message second.
uint32_t GripperServiceErrorCode(const absl::Status& status);

// Like `GripperServiceErrorCode`, for gripper services that drive the gripper
// through GPIO signals (the EOAT gripper services): additionally maps the GPIO
// client's write-session failures to `kGripperIoWriteFailedErrorCode` and
// unknown GPIO signals to `kGripperIoSignalsNotFoundErrorCode`. Other statuses
// of the GPIO server that the client forwards verbatim are deliberately left
// on `kGripperServiceErrorCode` (see the .cc file).
uint32_t GpioGripperServiceErrorCode(const absl::Status& status);

// Builds the skill error with `code` for a failed `status` of a gripper
// service. The user message is `what`, followed by the gRPC status code and, if
// the service sent one, the status message; the full status stays in the debug
// message and the status code is kept as the generic code.
absl::Status GripperServiceError(uint32_t code, absl::string_view what,
                                 const absl::Status& status);

}  // namespace intrinsic::skills

#endif  // INTRINSIC_MANIPULATION_SKILLS_GRIPPER_SKILL_ERRORS_H_
