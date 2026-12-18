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

#ifndef INTRINSIC_ICON_CONTROL_ACTIONS_TRAJECTORY_IMPEDANCE_ACTION_H_
#define INTRINSIC_ICON_CONTROL_ACTIONS_TRAJECTORY_IMPEDANCE_ACTION_H_

#include <stdbool.h>

#include <cstddef>
#include <memory>
#include <optional>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/actions/cartesian_impedance_parameters.h"
#include "intrinsic/icon/actions/trajectory_impedance_info.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/control/action_factory_context.h"
#include "intrinsic/icon/control/actions/admittance_state_variables.h"
#include "intrinsic/icon/control/algorithms/cartesian_impedance_controller.h"
#include "intrinsic/icon/control/algorithms/cartesian_impedance_trajectory.h"
#include "intrinsic/icon/control/algorithms/distance_tracker.h"
#include "intrinsic/icon/control/algorithms/is_settled_criterion.h"
#include "intrinsic/icon/control/parts/feature_interfaces.h"
#include "intrinsic/icon/control/rtcl_action.h"
#include "intrinsic/icon/control/slot_types.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/elements.h"
#include "intrinsic/kinematics/state.h"
#include "intrinsic/kinematics/types/joint_state.h"
#include "intrinsic/math/pose3.h"

namespace intrinsic::icon {

class TrajectoryImpedanceAction final
    : public intrinsic::icon::RtclActionInterface {
 public:
  TrajectoryImpedanceAction() = delete;

  static absl::StatusOr<std::unique_ptr<TrajectoryImpedanceAction>> Create(
      const TrajectoryImpedanceInfo::FixedParams& params_proto,
      ActionFactoryContext& context) INTRINSIC_NON_REALTIME_ONLY;

  static intrinsic_proto::icon::v1::ActionSignature GetSignature();

  // Resets current control targets and controller internal state.
  RealtimeStatus OnEnter(OnEnterParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;

  RealtimeStatus Sense(SenseParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;

  RealtimeStatus Control(ControlParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;

  RealtimeStatusOr<StateVariableValue> GetStateVariable(
      absl::string_view name) const override;

 private:
  TrajectoryImpedanceAction(
      RealtimeSlotId arm_slot_id, RealtimeSlotId ft_slot_id,
      kinematics::ElementId tip_id, size_t njoints, double icon_frequency_hz,
      std::unique_ptr<intrinsic::kinematics::Skeleton> skeleton,
      cartesian_impedance::AlgorithmConfiguration algorithm_config,
      cartesian_impedance::Constraints constraints,
      cartesian_impedance::StateVariableConfiguration state_variable_config,
      std::unique_ptr<CartesianImpedanceTrajectoryInterface>
          cartesian_impedance_trajectory,
      std::unique_ptr<NullspaceTrajectoryInterface> nullspace_trajectory,
      std::unique_ptr<MaximumTranslationalDistanceTracker> distance_tracker,
      std::unique_ptr<IsSettledCriterion> is_settled_criterion);

  RealtimeSlotId arm_slot_id_;
  RealtimeSlotId ft_slot_id_;
  int njoints_;
  const double icon_frequency_hz_;
  std::unique_ptr<intrinsic::kinematics::Skeleton> skeleton_;
  std::unique_ptr<CartesianImpedanceController> controller_;
  std::unique_ptr<CartesianImpedanceTrajectoryInterface>
      cartesian_impedance_trajectory_;
  std::unique_ptr<NullspaceTrajectoryInterface> nullspace_trajectory_;

  kinematics::ElementId tip_id_;

  cartesian_impedance::Constraints constraints_;
  cartesian_impedance::StateVariableConfiguration state_variable_config_;
  AdmittanceStateVariables state_variables_;

  std::optional<Pose3d> task_t_tool_start_;
  std::unique_ptr<MaximumTranslationalDistanceTracker> distance_tracker_;

  JointStatePVA joint_state_;
  std::optional<kinematics::State> state_ = std::nullopt;

  std::unique_ptr<IsSettledCriterion> is_settled_criterion_;

  // Phase variable of both Cartesian and nullspace motion generator combined.
  // The minimum of both values is used.
  double min_trajectory_phase_ = 0.0;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_CONTROL_ACTIONS_TRAJECTORY_IMPEDANCE_ACTION_H_
