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

#ifndef INTRINSIC_MANIPULATION_SKILLS_ENABLE_GRIPPER_ERROR_CODES_H_
#define INTRINSIC_MANIPULATION_SKILLS_ENABLE_GRIPPER_ERROR_CODES_H_

#include <cstdint>

#include "intrinsic/manipulation/skills/gripper_skill_errors.h"  // IWYU pragma: export

namespace intrinsic::skills {

// Error codes for enable_gripper skill, sync with
// enable_gripper_manifest.textproto. Besides the code below, the skill raises
// the shared gripper skill codes kGripperServiceErrorCode (10300; the gripper
// service rejected the enable request, the message names the underlying fault)
// and kGripperServiceUnreachableErrorCode (10304).
//
// The gripper service does not implement the ServiceState interface.
inline constexpr uint32_t kEnableGripperServiceStateNotSupportedErrorCode =
    10306;

}  // namespace intrinsic::skills

#endif  // INTRINSIC_MANIPULATION_SKILLS_ENABLE_GRIPPER_ERROR_CODES_H_
