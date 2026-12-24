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

#include "intrinsic/scene/mjspec/joint_to_mjspec.h"

#include <cmath>
#include <numbers>

#include "absl/base/nullability.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/scene/mjspec/mjspec_utils.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/proto/kinematics_component.pb.h"
#include "mujoco/mjspec.h"
#include "mujoco/mjtype.h"
#include "mujoco/mujoco.h"

namespace intrinsic {
namespace mjspec {
namespace {

// Resolves the normalized joint axis in the inboard frame, defaulting to `+Z`
// only when `kinematics.axis` is unset. Rejects non-finite and zero/near-zero
// axes.
absl::StatusOr<eigenmath::Vector3d> ResolveJointAxis(
    const intrinsic_proto::world::KinematicsComponent& kinematics,
    absl::string_view joint_name) {
  if (!kinematics.has_axis()) {
    return eigenmath::Vector3d::UnitZ();
  }
  const eigenmath::Vector3d axis =
      intrinsic_proto::FromProto(kinematics.axis());
  if (!axis.allFinite()) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name
           << "' has non-finite axis: " << axis.transpose();
  }
  const double max_abs = axis.cwiseAbs().maxCoeff();
  if (max_abs == 0.0) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name
           << "' has zero or near-zero axis: " << axis.transpose();
  }
  // Scales by the largest component to guard against overflow.
  const eigenmath::Vector3d scaled = axis / max_abs;
  const double scaled_norm = scaled.norm();
  if (max_abs <= 1e-12 && max_abs * scaled_norm <= 1e-12) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name
           << "' has zero or near-zero axis: " << axis.transpose();
  }
  return scaled / scaled_norm;
}

struct ResolvedJointLimits {
  mjtLimited limited = mjLIMITED_FALSE;
  double range[2] = {0.0, 0.0};
};

// Resolves MuJoCo joint limits from `kinematics.system_limits.fixed_limits`.
// Maps unset or `[-inf, +inf]` limits to `mjLIMITED_FALSE` and rejects NaN,
// inverted, one-sided, equal, `[+inf, +inf]`/`[-inf, -inf]`, or overflowing
// limits.
absl::StatusOr<ResolvedJointLimits> ResolveJointLimits(
    const intrinsic_proto::world::KinematicsComponent& kinematics,
    mjtJoint mj_joint_type, bool use_degrees, absl::string_view joint_name) {
  ResolvedJointLimits result;
  if (!kinematics.has_system_limits() ||
      !kinematics.system_limits().has_fixed_limits()) {
    return result;
  }
  const double lower = kinematics.system_limits().fixed_limits().lower();
  const double upper = kinematics.system_limits().fixed_limits().upper();
  if (std::isnan(lower) || std::isnan(upper) || lower > upper) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name << "' has invalid fixed limits [" << lower
           << ", " << upper << "].";
  }
  if (std::isinf(lower) && std::isinf(upper)) {
    if (lower < 0.0 && upper > 0.0) {
      return result;
    }
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name << "' has invalid infinite limits ["
           << lower << ", " << upper << "].";
  }
  if (std::isfinite(lower) != std::isfinite(upper)) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name << "' has one-sided fixed limits ["
           << lower << ", " << upper << "], which MuJoCo does not support.";
  }
  if (lower == upper) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name << "' has equal fixed limits [" << lower
           << ", " << upper << "], which MuJoCo does not support on limited "
           << "joints.";
  }
  // KinematicsComponent stores revolute limits in radians; converts to
  // degrees when the spec compiles angles in degrees.
  const double unit_scale = (mj_joint_type == mjJNT_HINGE && use_degrees)
                                ? (180.0 / std::numbers::pi)
                                : 1.0;
  const double scaled_lower = lower * unit_scale;
  const double scaled_upper = upper * unit_scale;
  if (!std::isfinite(scaled_lower) || !std::isfinite(scaled_upper) ||
      !(scaled_lower < scaled_upper)) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << joint_name << "' has overflowing fixed limits ["
           << lower << ", " << upper << "].";
  }
  result.limited = mjLIMITED_TRUE;
  result.range[0] = scaled_lower;
  result.range[1] = scaled_upper;
  return result;
}

}  // namespace

absl::StatusOr<mjsJoint* absl_nullable> AddJointToBody(
    mjSpec* absl_nonnull spec, mjsBody* absl_nonnull child_body,
    const intrinsic_proto::world::KinematicsComponent& kinematics,
    const JointProperties& properties) {
  using MotionType = intrinsic_proto::world::KinematicsComponent::MotionType;
  const MotionType motion_type = kinematics.motion_type();
  if (motion_type ==
      MotionType::KinematicsComponent_MotionType_MOTION_TYPE_FIXED) {
    // In MuJoCo, a child body without a joint is rigidly fixed to its parent.
    return nullptr;
  }

  mjtJoint mj_joint_type;
  switch (motion_type) {
    case MotionType::KinematicsComponent_MotionType_MOTION_TYPE_REVOLUTE:
      mj_joint_type = mjJNT_HINGE;
      break;
    case MotionType::KinematicsComponent_MotionType_MOTION_TYPE_PRISMATIC:
      mj_joint_type = mjJNT_SLIDE;
      break;
    default:
      return intrinsic::InvalidArgumentErrorBuilder()
             << "Unsupported joint motion type "
             << static_cast<int>(motion_type) << " for joint '"
             << properties.joint_name << "'.";
  }

  INTR_ASSIGN_OR_RETURN(const eigenmath::Vector3d axis,
                        ResolveJointAxis(kinematics, properties.joint_name));
  INTR_ASSIGN_OR_RETURN(
      const ResolvedJointLimits limits,
      ResolveJointLimits(kinematics, mj_joint_type, spec->compiler.degree != 0,
                         properties.joint_name));

  double effort = 0.0;
  if (kinematics.has_system_limits()) {
    effort = kinematics.system_limits().effort();
    // `+inf` is produced by `KinematicsComponent::ToProto()` when effort is
    // unlimited; only NaN and negative values (including `-inf`) are invalid.
    if (std::isnan(effort) || effort < 0.0) {
      return intrinsic::InvalidArgumentErrorBuilder()
             << "Joint '" << properties.joint_name
             << "' has invalid effort limit: " << effort;
    }
  }
  const double damping = kinematics.damping();
  if (!std::isfinite(damping) || damping < 0.0) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << properties.joint_name
           << "' has invalid damping: " << damping;
  }
  const double friction = kinematics.friction();
  if (!std::isfinite(friction) || friction < 0.0) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << properties.joint_name
           << "' has invalid friction: " << friction;
  }

  const eigenmath::Vector3d& anchor = properties.child_t_joint.translation();
  if (!anchor.allFinite()) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Joint '" << properties.joint_name
           << "' has non-finite child_t_joint translation: "
           << anchor.transpose();
  }

  mjsJoint* joint = mjs_addJoint(child_body, nullptr);
  if (absl::Status name_status =
          SetElementName(spec, joint->element, properties.joint_name);
      !name_status.ok()) {
    mjs_delete(spec, joint->element);
    return name_status;
  }
  joint->type = mj_joint_type;
  joint->ref = 0.0;

  // MuJoCo defines joint anchor and axis in the child body's local frame.
  // Rotating the inboard-frame `kinematics.axis` by `child_t_joint` is
  // equivalent for 1-DoF hinge/slide joints since actuation preserves the
  // joint axis.
  joint->pos[0] = anchor.x();
  joint->pos[1] = anchor.y();
  joint->pos[2] = anchor.z();

  const eigenmath::Vector3d axis_in_child =
      (properties.child_t_joint.quaternion().normalized() * axis).normalized();
  joint->axis[0] = axis_in_child.x();
  joint->axis[1] = axis_in_child.y();
  joint->axis[2] = axis_in_child.z();

  joint->limited = limits.limited;
  joint->range[0] = limits.range[0];
  joint->range[1] = limits.range[1];

  // Maps finite positive `system_limits.effort` to symmetric `actfrcrange`.
  if (effort > 0.0 && std::isfinite(effort)) {
    joint->actfrclimited = mjLIMITED_TRUE;
    joint->actfrcrange[0] = -effort;
    joint->actfrcrange[1] = effort;
  } else {
    joint->actfrclimited = mjLIMITED_FALSE;
    joint->actfrcrange[0] = 0.0;
    joint->actfrcrange[1] = 0.0;
  }
  joint->damping[0] = damping;
  joint->frictionloss = friction;

  return joint;
}

}  // namespace mjspec
}  // namespace intrinsic
