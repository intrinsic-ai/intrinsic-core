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

#include "intrinsic/icon/control/primitives/force_control/trajectory_action_builder.h"

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/cartesian_impedance.pb.h"
#include "intrinsic/icon/actions/force_trajectory_primitive_info.h"
#include "intrinsic/icon/actions/impedance_trajectory_generators.pb.h"
#include "intrinsic/icon/actions/trajectory_admittance_info.h"
#include "intrinsic/icon/control/primitives/force_control/force_primitive_utils.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/proto/cart_space.pb.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/kinematics/types/joint_limits.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon {

using ::intrinsic_proto::force::ForceTrajectoryPrimitive;
using ::intrinsic_proto::force::Push;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::intrinsic_proto::icon::actions::proto::LissajousImpedanceSearchPattern;

// If rotational oscillation is set, the default frequency of the oscillation
// around the motion direction axis is 1 Hz.
inline constexpr double kDefaultPushRotationalOscillationFrequency = 1.0;
// If rotational oscillation is set, the default amplitude of the oscillation
// around the motion direction axis is 0.17 radians (10 degrees).
inline constexpr double kDefaultPushRotationalOscillationAmplitude = 0.17;
// The default stiffness of the tool around the motion direction axis is 2
// Nm/rad.
inline constexpr double kDefaultPushRotationalOscillationStiffness = 2.0;
// Orthogonal to the motion direction axis the tool is stiff (100 Nm/rad).
inline constexpr double kDefaultPushRotationalNullspaceStiffness = 100.0;
// TODO(b/399622427): Set this to 0.0 once the bug is fixed.
inline constexpr double kDefaultZeroPatternSize = 1e-6;
// If translational oscillation is set, the default amplitude of the
// oscillation is 0.5 mm.
inline constexpr double kDefaultPushTranslationalOscillationAmplitude = 0.5e-3;
// If translational oscillation is set, the default maximum velocity of the
// oscillation is 10 mm/s.
inline constexpr double kDefaultPushTranslationalOscillationMaxVelocity = 0.01;
// The default stiffness orthogonal to the motion direction axis is 10 N/m.
inline constexpr double kDefaultPushTranslationalOscillationStiffness = 10.0;

namespace {

absl::Status ApplyPushParams(const Push& push, const Pose3d& base_t_task,
                             LissajousImpedanceSearchPattern& search_pattern) {
  search_pattern.set_search_force_newton(push.push_force());

  // Apply rotational oscillation parameters.
  {
    double frequency = 0;
    double amplitude = 0;

    if (push.has_rotational_oscillation()) {
      Push::RotationalOscillationParams params = push.rotational_oscillation();
      frequency = params.has_frequency()
                      ? params.frequency()
                      : kDefaultPushRotationalOscillationFrequency;
      amplitude = params.has_amplitude()
                      ? params.amplitude()
                      : kDefaultPushRotationalOscillationAmplitude;
    }
    search_pattern.set_yaw_oscillation_amplitude_rad(amplitude);
    search_pattern.set_yaw_oscillation_frequency_hz(frequency);

    double stiffness = kDefaultPushRotationalOscillationStiffness;
    if (push.controller_params().has_rotational_stiffness()) {
      stiffness = push.controller_params().rotational_stiffness();
    }
    search_pattern.set_rotational_virtual_stiffness_yaw(stiffness);
  }
  // Apply translational oscillation parameters.
  {
    double amplitude = kDefaultZeroPatternSize;
    double max_velocity = kDefaultPushTranslationalOscillationMaxVelocity;

    if (push.has_translational_oscillation()) {
      Push::TranslationalOscillationParams params =
          push.translational_oscillation();
      amplitude = params.has_amplitude()
                      ? params.amplitude()
                      : kDefaultPushTranslationalOscillationAmplitude;
      max_velocity = params.has_motion_velocity()
                         ? params.motion_velocity()
                         : kDefaultPushTranslationalOscillationMaxVelocity;
    }
    search_pattern.mutable_search_pattern_2d()->set_x_size(amplitude);
    search_pattern.mutable_search_pattern_2d()->set_y_size(amplitude);
    search_pattern.mutable_search_pattern_2d()->set_max_velocity(max_velocity);

    double stiffness = kDefaultPushTranslationalOscillationStiffness;
    if (push.controller_params().has_translational_stiffness()) {
      stiffness = push.controller_params().translational_stiffness();
    }
    search_pattern.set_translational_virtual_stiffness_x_y(stiffness);
  }

  search_pattern.set_rotational_virtual_stiffness_roll_pitch(
      kDefaultPushRotationalNullspaceStiffness);

  // The search pattern always lies in the x-y plane of the search pattern task
  // frame and the force is applied in its z direction. The user should be able
  // to push in all directions of the task frame. Therefore the search pattern
  // task frame is aligned in a way that the z axis of the search pattern task
  // frame points in the pushing direction.

  INTR_ASSIGN_OR_RETURN(
      const eigenmath::Vector3d push_direction_in_task_frame,
      force_primitive::UnitDirectionFromProto(push.motion_direction()));

  const auto task_frame_R_push_frame = eigenmath::Quaterniond::FromTwoVectors(
      eigenmath::Vector3d::UnitZ(), push_direction_in_task_frame);

  const Pose3d base_t_push_frame =
      base_t_task * Pose3d(task_frame_R_push_frame);
  *search_pattern.mutable_base_t_task() = icon::ToProto(base_t_push_frame);
  return absl::OkStatus();
}

void ApplyForceControlSettings(
    const ForceControlSettings& force_control_settings,
    TrajectoryAdmittanceInfo::FixedParams& fixed_params) {
  *fixed_params.mutable_algorithm_configuration()
       ->mutable_sensed_wrench_deadband() =
      force_control_settings.sensed_wrench_deadband();
  fixed_params.mutable_constraints()->set_enforce_cartesian_and_joint_limits(
      force_control_settings.enforce_cartesian_and_joint_limits());

  LissajousImpedanceSearchPattern& search_pattern =
      *fixed_params.mutable_lissajous_search_pattern();
  search_pattern.set_translational_virtual_inertia(
      force_control_settings.virtual_translational_inertia());
  search_pattern.set_rotational_virtual_inertia(
      force_control_settings.virtual_rotational_inertia());
}

}  // namespace

absl::StatusOr<TrajectoryAdmittanceInfo::FixedParams>
BuildTrajectoryAdmittanceParams(
    const ForceTrajectoryPrimitiveInfo::FixedParams& params) {
  if (!params.has_force_trajectory_primitive()) {
    return absl::InvalidArgumentError(
        "Force primitive is not supported for trajectory admittance. Use the "
        "ForcePrimitiveAction instead.");
  }
  const ForceTrajectoryPrimitive& force_primitive =
      params.force_trajectory_primitive();
  TrajectoryAdmittanceInfo::FixedParams fixed_params;
  ApplyForceControlSettings(params.force_control_settings(), fixed_params);

  LissajousImpedanceSearchPattern& search_pattern =
      *fixed_params.mutable_lissajous_search_pattern();

  INTR_ASSIGN_OR_RETURN(Pose3d base_t_task,
                        FromProto(params.task_params().robot_base_t_task()));

  INTR_ASSIGN_OR_RETURN(
      Pose3d tip_t_tool,
      FromProto(params.task_params().robot_tip_t_robot_tool()));
  *search_pattern.mutable_robot_tip_t_robot_tool() = icon::ToProto(tip_t_tool);

  INTR_ASSIGN_OR_RETURN(const double environment_stiffness,
                        force_primitive::GetEnvironmentStiffness(
                            params.task_params().environment_stiffness()));
  search_pattern.set_contact_stiffness(environment_stiffness);

  if (params.task_params().has_joint_limits()) {
    *fixed_params.mutable_constraints()->mutable_joint_limits() =
        params.task_params().joint_limits();
  }
  if (params.task_params().has_cartesian_limits()) {
    *fixed_params.mutable_constraints()->mutable_cartesian_limits() =
        params.task_params().cartesian_limits();
  }

  switch (params.force_trajectory_primitive().primitive_case()) {
    case ForceTrajectoryPrimitive::kPush: {
      INTR_RETURN_IF_ERROR(
          ApplyPushParams(force_primitive.push(), base_t_task, search_pattern));
      break;
    }
    default:
      return absl::InvalidArgumentError(
          "Force trajectory primitive is not set.");
  }

  return fixed_params;
}
}  // namespace intrinsic::icon
