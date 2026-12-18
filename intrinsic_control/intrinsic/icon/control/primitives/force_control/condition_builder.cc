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

#include "intrinsic/icon/control/primitives/force_control/condition_builder.h"

#include <array>
#include <cstddef>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "gloop/util/gtl/flat_set.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/cartesian_admittance_info.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/common/builtins.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/control/state_variable_path_parsing.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/math/twist.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon::force_primitive {
namespace {

// The minimal duration ensures that short force spikes when starting the
// motion do not trigger the reaction. This happens sometimes in simulation and
// makes the skill flaky.
inline constexpr double kMinActionDuration = 0.05;

// The InContact condition is satisfied if the sensed force is greater than
// `kInContactFactor` times the sensed wrench deadband.
inline constexpr double kInContactFactor = 2.0;

// The ForceReached condition is satisfied if the sensed force is greater than
// `kForceReachedThreshold` times the desired force.
inline constexpr double kForceReachedThreshold = 0.95;

// The default minimum displacement for latch detection.
inline constexpr double kDefaultMinimumDisplacementMeters = 1.0e-3;
// The default position error threshold for the Cartesian target reached
// condition.
inline constexpr double kDefaultPositionErrorThresholdMeters = 1.0e-3;
// The default orientation error threshold for the Cartesian target reached
// condition.
inline constexpr double kDefaultOrientationErrorThresholdRad =
    3.0 / 180.0 * M_PI;

// The set of supported state variables.
static constexpr auto kSupportedStateVariables =
    gtl::fixed_flat_set_of<absl::string_view>({
        kIsDone,
        CartesianAdmittanceInfo::kReferencePositionError,
        CartesianAdmittanceInfo::kReferencePositionErrorInDirection1,
        CartesianAdmittanceInfo::kReferencePositionErrorInDirection2,
        CartesianAdmittanceInfo::kReferencePositionErrorInDirection3,
        CartesianAdmittanceInfo::kReferenceOrientationError,
        CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis1,
        CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis2,
        CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis3,
        CartesianAdmittanceInfo::kStreamingInputMessageCount,
        CartesianAdmittanceInfo::kReferencePoseReached,
        CartesianAdmittanceInfo::kSettledForSeconds,
        CartesianAdmittanceInfo::kSensedForce,
        CartesianAdmittanceInfo::kSensedTorque,
        CartesianAdmittanceInfo::kSensedForceInDirection1,
        CartesianAdmittanceInfo::kSensedForceInDirection2,
        CartesianAdmittanceInfo::kSensedForceInDirection3,
        CartesianAdmittanceInfo::kSensedTorqueAboutAxis1,
        CartesianAdmittanceInfo::kSensedTorqueAboutAxis2,
        CartesianAdmittanceInfo::kSensedTorqueAboutAxis3,
        CartesianAdmittanceInfo::kManipulabilityIndex,
        CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
        CartesianAdmittanceInfo::kTranslationalDistanceTraveled,
        CartesianAdmittanceInfo::kMaximumTranslationalDisplacementInWindow,
        CartesianAdmittanceInfo::kIsSettled,
    });
static const std::array<absl::string_view, 3> kSensedForceStateVariables{
    CartesianAdmittanceInfo::kSensedForceInDirection1,
    CartesianAdmittanceInfo::kSensedForceInDirection2,
    CartesianAdmittanceInfo::kSensedForceInDirection3};

using ::intrinsic_proto::force::AlignRotationWithFrame;
using ::intrinsic_proto::force::AllForcePrimitives;
using ::intrinsic_proto::force::ApplyForce;
using ::intrinsic_proto::force::MakeContact;
using ::intrinsic_proto::force::Push;
using ::intrinsic_proto::icon::ForceControlSettings;

icon::Condition MinimumDuration() {
  return IsGreaterThan(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                       kMinActionDuration);
}

// Checks if the condition only uses supported state variables. Supported
// variables can either be state variable paths or one of the internal state
// variables. Returns a useful error message otherwise.
absl::Status CheckConditionUsesOnlySupportedVariables(
    const intrinsic_proto::icon::v1::Condition& condition) {
  switch (condition.condition_case()) {
    case intrinsic_proto::icon::v1::Condition::kComparison: {
      const auto& state_variable_name =
          condition.comparison().state_variable_name();
      if (!kSupportedStateVariables.contains(state_variable_name) &&
          !PathToNodeVec(state_variable_name).ok()) {
        return absl::InvalidArgumentError(
            absl::StrCat("Unsupported state variable: ",
                         condition.comparison().state_variable_name(),
                         ". Allowed state variables: ",
                         absl::StrJoin(kSupportedStateVariables, ", "),
                         " and state variable paths."));
      }
      return absl::OkStatus();
    }
    case intrinsic_proto::icon::v1::Condition::kConjunctionCondition:
      for (const intrinsic_proto::icon::v1::Condition& sub_condition :
           condition.conjunction_condition().conditions()) {
        INTR_RETURN_IF_ERROR(
            CheckConditionUsesOnlySupportedVariables(sub_condition));
      }
      return absl::OkStatus();
    case intrinsic_proto::icon::v1::Condition::kNegatedCondition:
      return CheckConditionUsesOnlySupportedVariables(
          condition.negated_condition().condition());
    default:
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported condition: ", condition.condition_case()));
  }
}

absl::StatusOr<icon::Condition> BuildIconCondition(
    const intrinsic_proto::icon::v1::Condition& icon_condition) {
  INTR_RETURN_IF_ERROR(
      CheckConditionUsesOnlySupportedVariables(icon_condition));
  return icon::FromProto(icon_condition);
}

double MinimumContactForce(const Wrench& sensed_wrench_deadband) {
  // TODO(b / 391098121) : Use the motion direction to determine the minimum
  //  contact force.
  return sensed_wrench_deadband.head<3>().maxCoeff();
}

absl::StatusOr<Condition> BuildInContactCondition(
    const AllForcePrimitives& force_primitive,
    const ForceControlSettings& force_control_settings) {
  const Wrench sensed_wrench_deadband =
      FromProto(force_control_settings.sensed_wrench_deadband());
  const double min_contact_force = MinimumContactForce(sensed_wrench_deadband);

  // ApplyForce has a special condition because it supports multiple forces.
  if (force_primitive.has_apply_force()) {
    const ApplyForce& apply_force = force_primitive.apply_force();

    std::vector<icon::Condition> in_contact_conditions = {MinimumDuration()};
    if (apply_force.forces().empty()) {
      return absl::InvalidArgumentError(
          "ApplyForce must have at least one force.");
    }
    const double switching_force = min_contact_force * kInContactFactor;
    for (size_t i = 0; i < apply_force.forces().size(); ++i) {
      in_contact_conditions.push_back(
          IsGreaterThan(kSensedForceStateVariables[i], switching_force));
    }
    return AllOf(in_contact_conditions);
  }

  return AllOf(
      {MinimumDuration(), IsGreaterThan(CartesianAdmittanceInfo::kSensedForce,
                                        kInContactFactor * min_contact_force)});
}

icon::Condition ForceReachedCondition(const double force_threshold) {
  return AllOf({MinimumDuration(),
                IsGreaterThan(CartesianAdmittanceInfo::kSensedForce,
                              kForceReachedThreshold * force_threshold)});
}

absl::StatusOr<Condition> BuildForceReachedCondition(
    const AllForcePrimitives& force_primitive,
    const ForceControlSettings& force_control_settings) {
  if (force_primitive.has_make_contact()) {
    const MakeContact& make_contact = force_primitive.make_contact();
    return ForceReachedCondition(make_contact.max_contact_force());
  } else if (force_primitive.has_push()) {
    const Push& push = force_primitive.push();
    return ForceReachedCondition(push.push_force());
  } else if (force_primitive.has_align_rotation_with_frame()) {
    const AlignRotationWithFrame& align_rotation_with_frame =
        force_primitive.align_rotation_with_frame();
    return ForceReachedCondition(align_rotation_with_frame.force().force());
  } else if (force_primitive.has_apply_force()) {
    const ApplyForce& apply_force = force_primitive.apply_force();
    std::vector<icon::Condition> force_reached_conditions = {MinimumDuration()};

    if (apply_force.forces().empty()) {
      return absl::InvalidArgumentError(
          "ApplyForce must have at least one force.");
    }
    for (size_t i = 0; i < apply_force.forces().size(); ++i) {
      force_reached_conditions.push_back(IsGreaterThan(
          kSensedForceStateVariables[i],
          kForceReachedThreshold * apply_force.forces(i).force()));
    }

    return AllOf(force_reached_conditions);
  }
  return absl::UnimplementedError(absl::StrCat(
      "ForceReached condition is not supported for force primitive: ",
      force_primitive.primitive_case()));
}

absl::StatusOr<icon::Condition> BuildTimeoutCondition(
    const ConditionPrimitive::Timeout& timeout) {
  if (timeout.timeout_seconds() <= 0.0) {
    return absl::InvalidArgumentError(
        absl::StrCat("Timeout must be greater than zero seconds. Value: ",
                     timeout.timeout_seconds()));
  }
  return IsGreaterThan(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                       timeout.timeout_seconds());
}

// Builds a condition that is satisfied when the maximum translational
// displacement in a window falls below a minimum displacement threshold.
// Returns an InvalidArgumentError if the `minimum_displacement_m` is less or
// equal to zero.
absl::StatusOr<icon::Condition> BuildLatchDetectedCondition(
    const ConditionPrimitive::LatchDetected& latch_detected) {
  const double minimum_displacement_m =
      latch_detected.has_minimum_displacement_m()
          ? latch_detected.minimum_displacement_m()
          : kDefaultMinimumDisplacementMeters;
  if (minimum_displacement_m <= 0.0) {
    return absl::InvalidArgumentError(
        absl::StrCat("Minimum displacement must be greater than zero. Value: ",
                     minimum_displacement_m, "."));
  }
  return IsLessThan(
      CartesianAdmittanceInfo::kMaximumTranslationalDisplacementInWindow,
      minimum_displacement_m);
}

absl::StatusOr<icon::Condition> BuildCartesianTargetReachedCondition(
    const AllForcePrimitives& force_primitive,
    const ConditionPrimitive::CartesianTargetReached&
        cartesian_target_reached) {
  if (!force_primitive.has_align_rotation_with_frame()) {
    // The AlignRotationWithFrame primitive is the only primitive which defines
    // a task_t_tool_reference_pose. For all other primitives, the
    // task_t_tool_reference_pose defaults to the start pose.
    return absl::InvalidArgumentError(
        "CartesianTargetReached condition is only supported for "
        "AlignRotationWithFrame.");
  }

  const double position_error_threshold_m =
      cartesian_target_reached.has_position_error_threshold_m()
          ? cartesian_target_reached.position_error_threshold_m()
          : kDefaultPositionErrorThresholdMeters;
  const double orientation_error_threshold_rad =
      cartesian_target_reached.has_orientation_error_threshold_rad()
          ? cartesian_target_reached.orientation_error_threshold_rad()
          : kDefaultOrientationErrorThresholdRad;
  if (position_error_threshold_m <= 0.0) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Position error threshold must be greater than zero. Value: ",
        position_error_threshold_m, "."));
  }
  if (orientation_error_threshold_rad <= 0.0) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Orientation error threshold must be greater than zero. Value: ",
        orientation_error_threshold_rad, "."));
  }
  switch (cartesian_target_reached.mode()) {
    case ConditionPrimitive::CartesianTargetReached::POSITION:
      return IsLessThan(CartesianAdmittanceInfo::kReferencePositionError,
                        position_error_threshold_m);
    case ConditionPrimitive::CartesianTargetReached::ORIENTATION:
      return IsLessThan(CartesianAdmittanceInfo::kReferenceOrientationError,
                        orientation_error_threshold_rad);
    case ConditionPrimitive::CartesianTargetReached::POSITION_AND_ORIENTATION:
      return AllOf(
          {IsLessThan(CartesianAdmittanceInfo::kReferencePositionError,
                      position_error_threshold_m),
           IsLessThan(CartesianAdmittanceInfo::kReferenceOrientationError,
                      orientation_error_threshold_rad)});
    default:
      return absl::InvalidArgumentError(absl::StrCat(
          "Unsupported mode: ", cartesian_target_reached.mode(), "."));
  }
}

}  // namespace

absl::StatusOr<icon::Condition> BuildCondition(
    const ConditionPrimitive& condition_primitive,
    const AllForcePrimitives& force_primitive,
    const ForceControlSettings& force_control_settings) {
  switch (condition_primitive.condition_case()) {
    case ConditionPrimitive::kInContact:
      return BuildInContactCondition(force_primitive, force_control_settings);
    case ConditionPrimitive::kIconCondition:
      return BuildIconCondition(condition_primitive.icon_condition());
    case ConditionPrimitive::kForceReached:
      return BuildForceReachedCondition(force_primitive,
                                        force_control_settings);
    case ConditionPrimitive::kTimeout:
      return BuildTimeoutCondition(condition_primitive.timeout());
    case ConditionPrimitive::kLatchDetected:
      return BuildLatchDetectedCondition(condition_primitive.latch_detected());
    case ConditionPrimitive::kCartesianTargetReached:
      return BuildCartesianTargetReachedCondition(
          force_primitive, condition_primitive.cartesian_target_reached());
    default:
      return absl::InvalidArgumentError(absl::StrCat(
          "Unsupported condition: ", condition_primitive.condition_case()));
  }
}

}  // namespace intrinsic::icon::force_primitive
