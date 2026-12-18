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

#ifndef INTRINSIC_ICON_ACTIONS_FORCE_TRAJECTORY_PRIMITIVE_INFO_H_
#define INTRINSIC_ICON_ACTIONS_FORCE_TRAJECTORY_PRIMITIVE_INFO_H_

#include "intrinsic/icon/actions/cartesian_admittance_action.pb.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"

namespace intrinsic::icon {

struct ForceTrajectoryPrimitiveInfo {
  static constexpr char kActionTypeName[] =
      "intrinsic.force_trajectory_primitive";
  static constexpr char kActionDescription[] =
      "Force trajectory primitive action for ICON using task-space admittance "
      "control. Used for force primitives that follow a trajectory.";

  // Use the same fixed params as the force primitive action.
  using FixedParams =
      intrinsic_proto::icon::actions::proto::ForcePrimitiveFixedParams;
};
}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_ACTIONS_FORCE_TRAJECTORY_PRIMITIVE_INFO_H_
