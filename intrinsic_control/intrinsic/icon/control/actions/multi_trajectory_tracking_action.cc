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

#include "intrinsic/icon/control/actions/multi_trajectory_tracking_action.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/icon/actions/multi_trajectory_tracking_action.pb.h"
#include "intrinsic/icon/actions/multi_trajectory_tracking_action_info.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/common/builtins.h"
#include "intrinsic/icon/control/action_factory_context.h"
#include "intrinsic/icon/control/actions/trajectory_tracker.h"
#include "intrinsic/icon/control/realtime_signal_types.h"
#include "intrinsic/icon/control/slot_types.h"
#include "intrinsic/icon/proto/generic_part_config.pb.h"
#include "intrinsic/icon/proto/joint_space.pb.h"
#include "intrinsic/icon/proto/joint_trajectory_conversion.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_guard.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/kinematics/types/joint_trajectories.h"
#include "intrinsic/util/fixed_vector.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon {

static_assert(MultiTrajectoryTrackingActionInfo::kMaxNumParts ==
              TrajectoryTracker::kMaxNumParts);

namespace {

using ::intrinsic_proto::icon::v1::BehaviorOverrideRequest;
using ActiveSlots =
    intrinsic::FixedVector<SlotInfo,
                           MultiTrajectoryTrackingActionInfo::kMaxNumParts>;

// Like std::max, but returns NaN if either argument is NaN, so a NaN from one
// arm is not hidden by the aggregate.
double NanPropagatingMax(const double current_max,
                         const double value) INTRINSIC_CHECK_REALTIME_SAFE {
  if (std::isnan(current_max) || value <= current_max) {
    return current_max;
  }
  return value;
}

RealtimeStatus ValidateSpeedOverride(const double speed_override)
    INTRINSIC_CHECK_REALTIME_SAFE {
  if (!(speed_override >= 0.0 && speed_override <= 1.0)) {
    return InvalidArgumentError(RealtimeStatus::StrCat(
        "speed_override must be in [0, 1], got ", speed_override));
  }
  return OkStatus();
}

absl::StatusOr<ActiveSlots> ResolveActiveSlots(ActionFactoryContext& context)
    INTRINSIC_NON_REALTIME_ONLY {
  ActiveSlots active_slots;
  // Slot 0 (arm_0) is always required, matching TrajectoryTrackingAction.
  INTR_ASSIGN_OR_RETURN(
      SlotInfo slot_0,
      context.GetSlotInfo(MultiTrajectoryTrackingActionInfo::GetSlotName(0)));
  active_slots.push_back(std::move(slot_0));

  for (size_t i = 1; i < MultiTrajectoryTrackingActionInfo::kMaxNumParts; ++i) {
    INTR_ASSIGN_OR_RETURN(
        std::optional<SlotInfo> slot_i,
        context.GetOptionalSlotInfo(
            MultiTrajectoryTrackingActionInfo::GetSlotName(i)));
    if (slot_i.has_value()) {
      if (active_slots.size() != i) {
        return absl::InvalidArgumentError(absl::StrCat(
            "Slot ", MultiTrajectoryTrackingActionInfo::GetSlotName(i),
            " is mapped, but preceding slot ",
            MultiTrajectoryTrackingActionInfo::GetSlotName(i - 1),
            " is not mapped. Mapped slots must be contiguous starting from ",
            MultiTrajectoryTrackingActionInfo::GetSlotName(0), "."));
      }
      active_slots.push_back(std::move(*slot_i));
    }
  }
  return active_slots;
}

absl::StatusOr<TrajectoryTracker::PartParams> BuildPartParams(
    const absl::string_view slot_name, const SlotInfo& arm_info,
    const intrinsic_proto::icon::JointTrajectoryPVA& trajectory_proto)
    INTRINSIC_NON_REALTIME_ONLY {
  if (!arm_info.config.generic_config().has_joint_limits_config()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "MultiTrajectoryTrackingAction requires joint limits for slot ",
        slot_name, " (part '", arm_info.config.name(), "')."));
  }
  const ::intrinsic_proto::icon::GenericJointLimitsConfig& joint_limits_config =
      arm_info.config.generic_config().joint_limits_config();

  INTR_ASSIGN_OR_RETURN(
      JointLimits planning_limits,
      ::intrinsic::FromProto(joint_limits_config.application_limits()),
      _ << " (slot " << slot_name << ")");
  INTR_ASSIGN_OR_RETURN(
      JointLimits system_limits,
      ::intrinsic::FromProto(joint_limits_config.system_limits()),
      _ << " (slot " << slot_name << ")");
  INTR_ASSIGN_OR_RETURN(intrinsic::JointTrajectoryPVA command_trajectory,
                        intrinsic::FromProto(trajectory_proto),
                        _ << " (slot " << slot_name << ")");

  // TODO(b/591578883): Drop once CheckCartesianArcLength rejects non-finite
  // arc lengths.
  if (const std::optional<absl::Span<const double>> arc_lengths =
          command_trajectory.cartesian_arc_lengths();
      arc_lengths.has_value()) {
    for (size_t i = 0; i < arc_lengths->size(); ++i) {
      if (!std::isfinite((*arc_lengths)[i])) {
        return absl::InvalidArgumentError(absl::StrCat(
            "Cartesian arc length at index ", i, " for slot ", slot_name,
            " must be finite, got ", (*arc_lengths)[i], "."));
      }
    }
  }

  return TrajectoryTracker::PartParams{
      .slot_id = arm_info.slot_id,
      .generic_config = arm_info.config.generic_config(),
      .planning_limits = std::move(planning_limits),
      .system_limits = std::move(system_limits),
      .command_trajectory = std::move(command_trajectory),
  };
}

}  // namespace

// static
absl::StatusOr<std::unique_ptr<MultiTrajectoryTrackingAction>>
MultiTrajectoryTrackingAction::Create(
    const MultiTrajectoryTrackingActionInfo::FixedParams& params_proto,
    ActionFactoryContext& context) {
  INTRINSIC_ASSERT_NON_REALTIME();

  INTR_ASSIGN_OR_RETURN(ActiveSlots active_slots, ResolveActiveSlots(context));

  if (static_cast<size_t>(params_proto.trajectories_size()) !=
      active_slots.size()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "MultiTrajectoryTrackingAction requires one trajectory per mapped "
        "slot: expected ",
        active_slots.size(), ", got ", params_proto.trajectories_size(), "."));
  }

  std::vector<TrajectoryTracker::PartParams> active_part_params;
  active_part_params.reserve(active_slots.size());
  for (size_t i = 0; i < active_slots.size(); ++i) {
    const std::string slot_name =
        MultiTrajectoryTrackingActionInfo::GetSlotName(i);
    INTR_ASSIGN_OR_RETURN(
        TrajectoryTracker::PartParams part_params,
        BuildPartParams(slot_name, active_slots[i],
                        params_proto.trajectories(static_cast<int>(i))));
    active_part_params.push_back(std::move(part_params));
  }

  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<TrajectoryTracker> trajectory_tracker,
      TrajectoryTracker::Create(std::move(active_part_params),
                                context.ServerConfig().frequency_hz()));
  INTR_ASSIGN_OR_RETURN(
      const RealtimeSignalId path_accurate_stop_signal_id,
      context.GetRealtimeSignalId(
          MultiTrajectoryTrackingActionInfo::kSignalPathAccurateStop));

  // Store the planned trajectory only after all fallible setup succeeds.
  context.StoreTrajectory(trajectory_tracker->GetTrajectory());

  return absl::WrapUnique(new MultiTrajectoryTrackingAction(
      std::move(trajectory_tracker), path_accurate_stop_signal_id));
}

MultiTrajectoryTrackingAction::MultiTrajectoryTrackingAction(
    std::unique_ptr<TrajectoryTracker> trajectory_tracker,
    const RealtimeSignalId path_accurate_stop_signal_id)
    : trajectory_tracker_(std::move(trajectory_tracker)),
      path_accurate_stop_signal_id_(path_accurate_stop_signal_id) {
  for (size_t i = 0; i < MultiTrajectoryTrackingActionInfo::kMaxNumParts; ++i) {
    part_state_variable_names_[i] = PerPartStateVariableNames{
        .is_settled =
            MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
                MultiTrajectoryTrackingActionInfo::kIsSettled, i),
        .is_settled_uncertainty =
            MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
                MultiTrajectoryTrackingActionInfo::kIsSettledUncertainty, i),
        .cartesian_arc_length_along_trajectory_meters =
            MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
                MultiTrajectoryTrackingActionInfo::
                    kCartesianArcLengthAlongTrajectoryMeters,
                i),
        .distance_to_final_setpoint =
            MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
                MultiTrajectoryTrackingActionInfo::kDistanceToFinalSetpoint, i),
    };
  }
}

RealtimeStatus MultiTrajectoryTrackingAction::OnEnter(
    const OnEnterParameters params) {
  if (path_accurate_stop_requested_) {
    return FailedPreconditionError(
        "Cannot re-enter MultiTrajectoryTrackingAction after a path-accurate "
        "stop.");
  }
  path_accurate_stop_signal_value_ = {};
  INTRINSIC_RT_RETURN_IF_ERROR(ValidateSpeedOverride(params.speed_override));
  return trajectory_tracker_->OnEnter(params.speed_override, params.slot_map);
}

RealtimeStatus MultiTrajectoryTrackingAction::Sense(
    const SenseParameters params) {
  INTRINSIC_RT_RETURN_IF_ERROR(trajectory_tracker_->Sense(params.slot_map));
  // Listen for path accurate stop request and store signal. Signal will only be
  // evaluated in Control() to avoid race conditions between Sense() and the
  // evaluation of state variables.
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      path_accurate_stop_signal_value_,
      params.signal_access.ReadSignal(path_accurate_stop_signal_id_));
  return OkStatus();
}

RealtimeStatus MultiTrajectoryTrackingAction::Control(
    const ControlParameters params) {
  INTRINSIC_RT_RETURN_IF_ERROR(ValidateSpeedOverride(params.speed_override));

  // Evaluate path accurate stop signal. This needs to happen in Control() to
  // avoid race conditions between Sense() and state variable evaluation. The
  // path accurate stop can only be triggered once; it is not possible to
  // recover from it and resume motion.
  if (!path_accurate_stop_requested_ &&
      path_accurate_stop_signal_value_.current_value) {
    INTRINSIC_RT_LOG(INFO)
        << "Path accurate stop requested at trajectory phase "
        << trajectory_tracker_->GetTrajectoryProgress();
    path_accurate_stop_requested_ = true;
    trajectory_tracker_->SetPathAccurateStopRequested();
  }

  // Pause can be requested and cleared.
  const bool pause_requested =
      params.requested_behavior_override ==
      BehaviorOverrideRequest::BEHAVIOR_OVERRIDE_REQUEST_PAUSE;
  if (pause_requested) {
    INTRINSIC_RT_LOG_THROTTLED(INFO)
        << "PAUSE requested at trajectory phase "
        << trajectory_tracker_->GetTrajectoryProgress();
  }

  const double combined_speed_override_factor =
      (path_accurate_stop_requested_ || pause_requested)
          ? 0.0
          : params.speed_override;

  return trajectory_tracker_->Control(combined_speed_override_factor,
                                      params.slot_map);
}

RealtimeStatusOr<StateVariableValue>
MultiTrajectoryTrackingAction::GetStateVariable(
    const absl::string_view name) const {
  if (name == kIsDone) {
    return StateVariableValue(trajectory_tracker_->IsDone());
  }
  if (name == MultiTrajectoryTrackingActionInfo::kIsSettled) {
    for (size_t i = 0; i < trajectory_tracker_->GetNumParts(); ++i) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(const bool is_settled,
                                    trajectory_tracker_->IsSettled(i));
      if (!is_settled) {
        return StateVariableValue(false);
      }
    }
    return StateVariableValue(true);
  }
  if (name == MultiTrajectoryTrackingActionInfo::kIsSettledUncertainty) {
    double max_uncertainty = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < trajectory_tracker_->GetNumParts(); ++i) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          const double uncertainty,
          trajectory_tracker_->GetIsSettledUncertainty(i));
      max_uncertainty = NanPropagatingMax(max_uncertainty, uncertainty);
    }
    return StateVariableValue(max_uncertainty);
  }
  if (name == MultiTrajectoryTrackingActionInfo::kTrajectoryProgress) {
    return StateVariableValue(trajectory_tracker_->GetTrajectoryProgress());
  }
  if (name ==
      MultiTrajectoryTrackingActionInfo::kTimeSinceTrajectoryStartSeconds) {
    return StateVariableValue(
        trajectory_tracker_->GetWallTimePassedSinceTrajectoryStart());
  }
  // Aggregate Cartesian arc length reports arm_0's arc length (a single tip's
  // path length is not meaningfully reducible across arms); callers that need
  // other arms' arc lengths should read the per-part variables.
  if (name == MultiTrajectoryTrackingActionInfo::
                  kCartesianArcLengthAlongTrajectoryMeters) {
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        const double cart_arc_length,
        trajectory_tracker_->GetCartesianArcLength(0));
    return StateVariableValue(cart_arc_length);
  }
  // Aggregate distance to final setpoint reports the maximum Euclidean joint
  // distance across mapped arms (propagating NaN); callers that need individual
  // arm distances should read the per-part variables.
  if (name == MultiTrajectoryTrackingActionInfo::kDistanceToFinalSetpoint) {
    double max_distance = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < trajectory_tracker_->GetNumParts(); ++i) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          const double distance,
          trajectory_tracker_->GetDistanceToFinalSetpoint(i));
      max_distance = NanPropagatingMax(max_distance, distance);
    }
    return StateVariableValue(max_distance);
  }
  if (name == MultiTrajectoryTrackingActionInfo::kTrajectoryDoneForSeconds) {
    return StateVariableValue(
        trajectory_tracker_->GetTrajectoryDoneForSeconds());
  }

  const size_t num_parts = trajectory_tracker_->GetNumParts();
  for (size_t i = 0; i < num_parts; ++i) {
    const PerPartStateVariableNames& names = part_state_variable_names_[i];
    if (name == names.is_settled) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(const bool is_settled,
                                    trajectory_tracker_->IsSettled(i));
      return StateVariableValue(is_settled);
    }
    if (name == names.is_settled_uncertainty) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          const double uncertainty,
          trajectory_tracker_->GetIsSettledUncertainty(i));
      return StateVariableValue(uncertainty);
    }
    if (name == names.distance_to_final_setpoint) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          const double distance,
          trajectory_tracker_->GetDistanceToFinalSetpoint(i));
      return StateVariableValue(distance);
    }
    if (name == names.cartesian_arc_length_along_trajectory_meters) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          const double cart_arc_length,
          trajectory_tracker_->GetCartesianArcLength(i));
      return StateVariableValue(cart_arc_length);
    }
  }
  // The signature advertises the per-part variables of optional slots too. For
  // an unmapped slot the tracker would return OutOfRangeError; report NotFound
  // instead so clients can tell "unmapped" from a programming error.
  for (size_t i = num_parts;
       i < MultiTrajectoryTrackingActionInfo::kMaxNumParts; ++i) {
    const PerPartStateVariableNames& names = part_state_variable_names_[i];
    if (name == names.is_settled || name == names.is_settled_uncertainty ||
        name == names.cartesian_arc_length_along_trajectory_meters ||
        name == names.distance_to_final_setpoint) {
      return NotFoundError(RealtimeStatus::StrCat(
          "No mapped slot for state variable '", name, "'"));
    }
  }
  return NotFoundError(
      RealtimeStatus::StrCat("Unknown state variable '", name, "'"));
}

}  // namespace intrinsic::icon
