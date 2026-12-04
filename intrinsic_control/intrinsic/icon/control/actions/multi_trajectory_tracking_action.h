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

#ifndef INTRINSIC_ICON_CONTROL_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_H_
#define INTRINSIC_ICON_CONTROL_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_H_

#include <array>
#include <memory>
#include <string>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/actions/multi_trajectory_tracking_action_info.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/control/action_factory_context.h"
#include "intrinsic/icon/control/actions/trajectory_tracker.h"
#include "intrinsic/icon/control/realtime_signal_types.h"
#include "intrinsic/icon/control/rtcl_action.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace intrinsic::icon {

// Follows a given set of intrinsic::JointTrajectoryPVAs synchronously across
// multiple arm parts using a single shared TrajectoryTracker, and uses quintic
// splining to interpolate between the discretized states. For each arm, the
// previously commanded robot position/velocity setpoint must be within
// `kMaxInitialJointPositionDeviation`/`kMaxInitialJointVelocityDeviation` of
// the first joint state of its trajectory. A per-arm residual controller is
// applied to compensate for initial state deviations smaller than those
// thresholds.
class MultiTrajectoryTrackingAction final : public RtclActionInterface {
 public:
  // Creates the action for the mapped slots and trajectories in `params_proto`
  // (see MultiTrajectoryTrackingActionFixedParams) and stores the planned
  // trajectory in `context`.
  //
  // Returns NotFoundError if arm_0 is unmapped, InvalidArgumentError on slot
  // or limit/arc-length validation errors, FailedPreconditionError on invalid
  // trajectories, and UnimplementedError for
  // DYNAMIC_LIMITS_CHECK_MODE_CHECK_NONE with N > 1.
  static absl::StatusOr<std::unique_ptr<MultiTrajectoryTrackingAction>> Create(
      const MultiTrajectoryTrackingActionInfo::FixedParams& params_proto,
      ActionFactoryContext& context) INTRINSIC_NON_REALTIME_ONLY;

  ~MultiTrajectoryTrackingAction() override = default;

  // Returns FailedPreconditionError if a path-accurate stop was previously
  // requested on this action instance (non-recoverable).
  RealtimeStatus OnEnter(OnEnterParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;
  RealtimeStatus Sense(SenseParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;
  RealtimeStatus Control(ControlParameters params)
      INTRINSIC_CHECK_REALTIME_SAFE override;

  // Returns the value of the state variable `name`.
  //
  // Aggregate variables reduce over the mapped arms as described in
  // MultiTrajectoryTrackingActionInfo. Returns NotFoundError if `name` is
  // unknown or belongs to an unmapped slot arm_i (the TrajectoryTracker is
  // never queried for an unmapped part). Returns FailedPreconditionError if
  // Cartesian arc length is requested for an arm whose trajectory omitted
  // Cartesian arc lengths.
  RealtimeStatusOr<StateVariableValue> GetStateVariable(
      absl::string_view name) const INTRINSIC_CHECK_REALTIME_SAFE override;

 private:
  MultiTrajectoryTrackingAction(
      std::unique_ptr<TrajectoryTracker> trajectory_tracker,
      RealtimeSignalId path_accurate_stop_signal_id);

  std::unique_ptr<TrajectoryTracker> trajectory_tracker_;

  const RealtimeSignalId path_accurate_stop_signal_id_;
  SignalValue path_accurate_stop_signal_value_;
  bool path_accurate_stop_requested_ = false;

  // Precomputed in the constructor so GetStateVariable does not allocate.
  struct PerPartStateVariableNames {
    std::string is_settled;
    std::string is_settled_uncertainty;
    std::string cartesian_arc_length_along_trajectory_meters;
    std::string distance_to_final_setpoint;
  };

  std::array<PerPartStateVariableNames,
             MultiTrajectoryTrackingActionInfo::kMaxNumParts>
      part_state_variable_names_;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_CONTROL_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_H_
