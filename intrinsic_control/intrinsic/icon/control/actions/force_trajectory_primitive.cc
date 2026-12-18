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

#include "intrinsic/icon/control/actions/force_trajectory_primitive.h"

#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/icon/actions/force_trajectory_primitive_info.h"
#include "intrinsic/icon/actions/trajectory_admittance_info.h"
#include "intrinsic/icon/control/action_factory_context.h"
#include "intrinsic/icon/control/actions/trajectory_admittance_action.h"
#include "intrinsic/icon/control/actions/trajectory_impedance_action.h"
#include "intrinsic/icon/control/primitives/force_control/trajectory_action_builder.h"
#include "intrinsic/icon/control/rtcl_action.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon::force_trajectory_primitive {

absl::StatusOr<std::unique_ptr<RtclActionInterface>> Create(
    const ForceTrajectoryPrimitiveInfo::FixedParams& params_proto,
    ActionFactoryContext& context) {
  INTR_ASSIGN_OR_RETURN(TrajectoryAdmittanceInfo::FixedParams action_params,
                        BuildTrajectoryAdmittanceParams(params_proto));

  if (params_proto.force_control_settings().use_impedance_control()) {
    const TrajectoryImpedanceInfo::FixedParams impedance_params = action_params;
    return TrajectoryImpedanceAction::Create(impedance_params, context);
  }

  return TrajectoryAdmittanceAction::Create(action_params, context);
}

}  // namespace intrinsic::icon::force_trajectory_primitive
