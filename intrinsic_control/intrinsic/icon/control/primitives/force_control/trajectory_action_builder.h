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

#ifndef INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_TRAJECTORY_ACTION_BUILDER_H_
#define INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_TRAJECTORY_ACTION_BUILDER_H_

#include "absl/status/statusor.h"
#include "intrinsic/icon/actions/cartesian_admittance_action.pb.h"
#include "intrinsic/icon/actions/force_trajectory_primitive_info.h"
#include "intrinsic/icon/actions/trajectory_admittance_info.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"

namespace intrinsic::icon {

// Builds the parameters for a TrajectoryAdmittance action from the force
// primitive parameters. Applies reasonable hard-coded default parameters for
// input variables not defined explicitly as `FixedParams`.
absl::StatusOr<TrajectoryAdmittanceInfo::FixedParams>
BuildTrajectoryAdmittanceParams(
    const ForceTrajectoryPrimitiveInfo::FixedParams& params);

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_TRAJECTORY_ACTION_BUILDER_H_
