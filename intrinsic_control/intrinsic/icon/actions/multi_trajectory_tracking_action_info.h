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

#ifndef INTRINSIC_ICON_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_INFO_H_
#define INTRINSIC_ICON_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_INFO_H_

#include <cstddef>
#include <string>

#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/actions/multi_trajectory_tracking_action.pb.h"
#include "intrinsic/icon/actions/trajectory_tracking_action_info.h"
#include "intrinsic/icon/testing/realtime_annotations.h"

namespace intrinsic::icon {

// Names and descriptions for MultiTrajectoryTrackingAction.
//
// The part slots of this action are `GetSlotName(i)` ("arm_0" .. "arm_2"). The
// inherited `TrajectoryTrackingActionInfo::kSlotName` ("arm") and
// `kSlotDescription` are hidden in a `private:` section so accidental use on
// this struct fails at compile time.
//
// The aggregate state variables reuse the single-arm names, but their
// descriptions below shadow the inherited ones to state how each value is
// reduced across the mapped arms.
struct MultiTrajectoryTrackingActionInfo : public TrajectoryTrackingActionInfo {
  static constexpr char kActionTypeName[] =
      "intrinsic.multi_trajectory_tracking";
  static constexpr char kActionDescription[] =
      "Tracks a given set of JointTrajectoryPVAs synchronously across multiple "
      "arm parts on a single shared trajectory phase. Each trajectory is given "
      "as triples of joint positions, velocities and accelerations with "
      "time-stamps. This action assumes that the provided trajectories are "
      "feasible and performs no collision checking before or during execution. "
      "Employs a differentially consistent spline for fine-interpolation "
      "between provided setpoints. Trajectory execution slows down/speeds up "
      "all arms together according to the speed override factor in a "
      "differentially consistent and time-optimal way; accelerations will "
      "temporarily exceed nominal trajectory accelerations (but not system "
      "limits). The provided trajectories must not violate system limits. "
      "Holds per-arm residual controllers for initial deviations and per-arm "
      "settling state estimators after playback (see `is_settled`). If a "
      "provided trajectory ends in a non-zero velocity terminal state, the "
      "caller is responsible for appending a differentially consistent motion "
      "or controller.";
  // Maximum number of arm parts supported by a single
  // MultiTrajectoryTrackingAction (matches TrajectoryTracker::kMaxNumParts).
  static constexpr size_t kMaxNumParts = 3;
  static constexpr char kBehaviorOverridePauseDescription[] =
      "Decelerates smoothly to a stop on the trajectory path. Resumes motion "
      "when requested.";

  static constexpr char kIsSettledDescription[] =
      "True if and only if every mapped arm reports 'settled' (logical AND "
      "over arm_0..arm_{N-1}). An arm reports 'settled' as soon as it has "
      "reached a settled state after tracking its trajectory, only if its "
      "target velocity was zero.";
  static constexpr char kIsSettledUncertaintyDescription[] =
      "Maximum over the mapped arms of the per-arm settling uncertainty in "
      "[0,1]. 1 means maximum uncertainty (some arm is not settled), and 0 "
      "minimum uncertainty (all arms have settled). NaN if any arm reports "
      "NaN.";
  static constexpr char kTrajectoryProgressDescription[] =
      "A value between 0.0 and 1.0 describing the progress along the shared "
      "nominal trajectory phase of all arms, where 1.0 means that the final "
      "setpoint has been reached. Describes the progress along setpoints, and "
      "not the actual physical robot state.";
  static constexpr char kCartesianArcLengthAlongTrajectoryMetersDescription[] =
      "The current Cartesian arc length in meters along arm_0's trajectory "
      "since trajectory start, i.e. the translational distance traversed by "
      "arm_0's tip, as defined in the trajectory planning. Use the per-part "
      "variables for the other arms.";
  static constexpr char kDistanceToFinalSetpointDescription[] =
      "Maximum over the mapped arms of the Euclidean norm of the difference "
      "between the arm's final trajectory position setpoint and its currently "
      "sensed joint position. NaN if any arm reports NaN.";
  static constexpr char kUnmappedPartStateVariableNote[] =
      "Reading this state variable fails with NOT_FOUND if the slot is not "
      "mapped for this action.";

  // Returns the name of the part slot with index `part_index`, formatted as
  // "<kSlotName>_<part_index>" (e.g. "arm_1"). Valid indices are
  // [0, kMaxNumParts); callers must check this.
  static std::string GetSlotName(size_t part_index)
      INTRINSIC_NON_REALTIME_ONLY {
    return absl::StrCat(TrajectoryTrackingActionInfo::kSlotName, "_",
                        part_index);
  }

  // Returns the name of the per-part state variable `base_name` for the part
  // slot with index `part_index`, formatted as "<base_name>_<part_index>"
  // (e.g. "is_settled_1"). Valid indices are [0, kMaxNumParts); callers must
  // check this.
  static std::string GetPartStateVariableName(absl::string_view base_name,
                                              size_t part_index)
      INTRINSIC_NON_REALTIME_ONLY {
    return absl::StrCat(base_name, "_", part_index);
  }

  // Prefixes a base description with the corresponding slot name, so per-part
  // descriptions stay in sync with GetSlotName() instead of repeating a
  // hardcoded "Arm" literal at every call site.
  static std::string GetPartDescription(absl::string_view base_description,
                                        size_t part_index)
      INTRINSIC_NON_REALTIME_ONLY {
    return absl::StrCat(GetSlotName(part_index), ": ", base_description);
  }

  // Prefixes `base_description` with the corresponding slot name, normalizes
  // trailing whitespace and period, and for optional slots (`part_index > 0`)
  // appends kUnmappedPartStateVariableNote.
  static std::string GetPartStateVariableDescription(
      absl::string_view base_description,
      size_t part_index) INTRINSIC_NON_REALTIME_ONLY {
    const absl::string_view trimmed =
        absl::StripTrailingAsciiWhitespace(base_description);
    const absl::string_view sentence_end =
        (!trimmed.empty() && trimmed.back() != '.') ? "." : "";
    if (part_index == 0) {
      return absl::StrCat(GetPartDescription(trimmed, part_index),
                          sentence_end);
    }
    return absl::StrCat(GetPartDescription(trimmed, part_index), sentence_end,
                        " ", kUnmappedPartStateVariableNote);
  }

  using FixedParams =
      intrinsic_proto::icon::actions::MultiTrajectoryTrackingActionFixedParams;

 private:
  // Hide single-arm slot constants; valid slots for this action are
  // GetSlotName(i) for i in [0, kMaxNumParts).
  using TrajectoryTrackingActionInfo::kSlotDescription;
  using TrajectoryTrackingActionInfo::kSlotName;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_ACTIONS_MULTI_TRAJECTORY_TRACKING_ACTION_INFO_H_
