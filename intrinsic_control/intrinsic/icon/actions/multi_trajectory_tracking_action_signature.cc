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

#include "intrinsic/icon/actions/multi_trajectory_tracking_action_signature.h"

#include <cstddef>

#include "absl/container/flat_hash_set.h"
#include "absl/log/check.h"
#include "intrinsic/icon/actions/action_utils.h"
#include "intrinsic/icon/actions/multi_trajectory_tracking_action_info.h"
#include "intrinsic/icon/actions/trajectory_tracking_action_info.h"
#include "intrinsic/icon/common/builtins.h"
#include "intrinsic/icon/proto/v1/types.pb.h"

namespace intrinsic::icon {

intrinsic_proto::icon::v1::ActionSignature
GetMultiTrajectoryTrackingActionSignature() {
  ActionSignatureBuilder b(
      MultiTrajectoryTrackingActionInfo::kActionTypeName,
      MultiTrajectoryTrackingActionInfo::kActionDescription);

  CHECK_OK(b.SetFixedParametersType<
           MultiTrajectoryTrackingActionInfo::FixedParams>());

  const absl::flat_hash_set<intrinsic_proto::icon::v1::FeatureInterfaceTypes>
      arm_feature_interfaces = {
          intrinsic_proto::icon::v1::FeatureInterfaceTypes::
              FEATURE_INTERFACE_JOINT_POSITION,
          intrinsic_proto::icon::v1::FeatureInterfaceTypes::
              FEATURE_INTERFACE_JOINT_POSITION_SENSOR,
          intrinsic_proto::icon::v1::FeatureInterfaceTypes::
              FEATURE_INTERFACE_JOINT_VELOCITY_ESTIMATOR,
          intrinsic_proto::icon::v1::FeatureInterfaceTypes::
              FEATURE_INTERFACE_JOINT_LIMITS,
      };

  // Slot 0 (arm_0) is required; slots 1..kMaxNumParts-1 are optional
  // additional arms registered via AddOptionalPartSlot so that any mapped
  // arm is still strictly required to provide all arm_feature_interfaces.
  CHECK_OK(
      b.AddPartSlot(MultiTrajectoryTrackingActionInfo::GetSlotName(0),
                    MultiTrajectoryTrackingActionInfo::GetPartDescription(
                        TrajectoryTrackingActionInfo::kSlotDescription, 0),
                    /*required_feature_interfaces=*/arm_feature_interfaces));
  for (size_t i = 1; i < MultiTrajectoryTrackingActionInfo::kMaxNumParts; ++i) {
    CHECK_OK(b.AddOptionalPartSlot(
        MultiTrajectoryTrackingActionInfo::GetSlotName(i),
        MultiTrajectoryTrackingActionInfo::GetPartDescription(
            TrajectoryTrackingActionInfo::kSlotDescription, i),
        /*required_feature_interfaces=*/arm_feature_interfaces));
  }

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_BOOL>(
      kIsDone, kIsDoneDescription));

  // Aggregate state variables over all mapped arms. Their descriptions in
  // MultiTrajectoryTrackingActionInfo state how each value is reduced.
  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_BOOL>(
      MultiTrajectoryTrackingActionInfo::kIsSettled,
      MultiTrajectoryTrackingActionInfo::kIsSettledDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::kIsSettledUncertainty,
      MultiTrajectoryTrackingActionInfo::kIsSettledUncertaintyDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::kTrajectoryProgress,
      MultiTrajectoryTrackingActionInfo::kTrajectoryProgressDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::kTimeSinceTrajectoryStartSeconds,
      MultiTrajectoryTrackingActionInfo::
          kTimeSinceTrajectoryStartSecondsDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::
          kCartesianArcLengthAlongTrajectoryMeters,
      MultiTrajectoryTrackingActionInfo::
          kCartesianArcLengthAlongTrajectoryMetersDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::kDistanceToFinalSetpoint,
      MultiTrajectoryTrackingActionInfo::kDistanceToFinalSetpointDescription));

  CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                  StateVariableInfo::TYPE_DOUBLE>(
      MultiTrajectoryTrackingActionInfo::kTrajectoryDoneForSeconds,
      MultiTrajectoryTrackingActionInfo::kTrajectoryDoneForSecondsDescription));

  // Per-part variables for the quantities that differ between arms. Phase,
  // time and completion are shared by all arms and only exposed as the
  // aggregate variables above. Reading a per-part variable of an optional
  // unmapped slot (i >= 1) returns NotFoundError.
  for (size_t i = 0; i < MultiTrajectoryTrackingActionInfo::kMaxNumParts; ++i) {
    CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                    StateVariableInfo::TYPE_BOOL>(
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
            MultiTrajectoryTrackingActionInfo::kIsSettled, i),
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableDescription(
            TrajectoryTrackingActionInfo::kIsSettledDescription, i)));

    CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                    StateVariableInfo::TYPE_DOUBLE>(
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
            MultiTrajectoryTrackingActionInfo::kIsSettledUncertainty, i),
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableDescription(
            TrajectoryTrackingActionInfo::kIsSettledUncertaintyDescription,
            i)));

    CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                    StateVariableInfo::TYPE_DOUBLE>(
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
            MultiTrajectoryTrackingActionInfo::
                kCartesianArcLengthAlongTrajectoryMeters,
            i),
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableDescription(
            TrajectoryTrackingActionInfo::
                kCartesianArcLengthAlongTrajectoryMetersDescription,
            i)));

    CHECK_OK(b.AddStateVariable<intrinsic_proto::icon::v1::ActionSignature::
                                    StateVariableInfo::TYPE_DOUBLE>(
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableName(
            MultiTrajectoryTrackingActionInfo::kDistanceToFinalSetpoint, i),
        MultiTrajectoryTrackingActionInfo::GetPartStateVariableDescription(
            TrajectoryTrackingActionInfo::kDistanceToFinalSetpointDescription,
            i)));
  }

  CHECK_OK(b.AddRealtimeSignal(
      MultiTrajectoryTrackingActionInfo::kSignalPathAccurateStop,
      MultiTrajectoryTrackingActionInfo::kSignalPathAccurateStopDescription));

  CHECK_OK(b.AddSupportedBehaviorOverride(
      intrinsic_proto::icon::v1::BehaviorOverrideRequest::
          BEHAVIOR_OVERRIDE_REQUEST_PAUSE,
      MultiTrajectoryTrackingActionInfo::kBehaviorOverridePauseDescription));

  return b.Finish();
}

}  // namespace intrinsic::icon
