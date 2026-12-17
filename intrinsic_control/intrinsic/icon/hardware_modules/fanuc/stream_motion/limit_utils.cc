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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"

namespace fanuc::stream_motion {

// Factor used for scaling the velocity, acceleration and jerk limits reported
// by the controller.
constexpr double kSystemLimitFactor{0.98};
// Factor used to scale the system limits with to obtain the application limits.
constexpr double kApplicationLimitFactor{0.9499};

namespace {

// Returns true if velocity, acceleration, and jerk limits are all finite and
// strictly positive.
bool HasPositiveFiniteLimits(const intrinsic::JointLimits& limits) {
  return limits.max_velocity.allFinite() &&
         limits.max_acceleration.allFinite() && limits.max_jerk.allFinite() &&
         (limits.max_velocity.array() > 0.0).all() &&
         (limits.max_acceleration.array() > 0.0).all() &&
         (limits.max_jerk.array() > 0.0).all();
}

// Validates that every entry in `limits` has consistent internal vector sizes
// and optionally whether these are consistent with a desired number of joints.
intrinsic::icon::RealtimeStatus ValidateLimitTable(
    absl::Span<const intrinsic::JointLimits> limits,
    const std::optional<intrinsic::eigenmath::VectorXd::Index>
        expected_num_joints = std::nullopt) {
  for (size_t i = 0; i < limits.size(); ++i) {
    if (!limits[i].IsSizeConsistent()) {
      return intrinsic::icon::InvalidArgumentError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Limit table entry ", i, " has inconsistent joint sizes."));
    }
    if (expected_num_joints.has_value() &&
        limits[i].size() != expected_num_joints.value()) {
      return intrinsic::icon::InvalidArgumentError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Inconsistent joint count at entry ", i, " (", limits[i].size(),
              " != ", expected_num_joints.value(), ")."));
    }
    if (!limits[i].max_velocity.allFinite() ||
        !limits[i].max_acceleration.allFinite() ||
        !limits[i].max_jerk.allFinite()) {
      return intrinsic::icon::InvalidArgumentError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Limit table entry ", i, " contains non-finite values."));
    }
    if ((limits[i].max_velocity.array() <= 0.0).any() ||
        (limits[i].max_acceleration.array() <= 0.0).any() ||
        (limits[i].max_jerk.array() <= 0.0).any()) {
      return intrinsic::icon::InvalidArgumentError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Limit table entry ", i, " contains non-positive values."));
    }
  }
  return intrinsic::icon::OkStatus();
}

// Add the limits for velocity, acceleration, jerk and torque according to:
// result = lhs + rhs. The lhs is used for the minimum and maximum position.
intrinsic::JointLimits AddLimits(const intrinsic::JointLimits& lhs,
                                 const intrinsic::JointLimits& rhs) {
  intrinsic::JointLimits out{lhs};
  out.max_velocity = lhs.max_velocity + rhs.max_velocity;
  out.max_acceleration = lhs.max_acceleration + rhs.max_acceleration;
  out.max_jerk = lhs.max_jerk + rhs.max_jerk;
  out.max_torque = lhs.max_torque + rhs.max_torque;
  return out;
}

// Substract the limits for velocity, acceleration, jerk and torque according to
// result = lhs - rhs. The lhs is used for the minimum and maximum position.
intrinsic::JointLimits DiffLimits(const intrinsic::JointLimits& lhs,
                                  const intrinsic::JointLimits& rhs) {
  intrinsic::JointLimits out{lhs};
  out.max_velocity = lhs.max_velocity - rhs.max_velocity;
  out.max_acceleration = lhs.max_acceleration - rhs.max_acceleration;
  out.max_jerk = lhs.max_jerk - rhs.max_jerk;
  out.max_torque = lhs.max_torque - rhs.max_torque;
  return out;
}

// The second and third joint are coupled. We therefore take the conservative of
// computing these limits by using half of the minimum of the two limits for
// both coupled joints.
intrinsic::icon::RealtimeStatusOr<intrinsic::eigenmath::VectorNd>
LimitCoupledJoints(const intrinsic::eigenmath::VectorNd& values) {
  if (values.size() < 3) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Expected at least 3 joints for coupled joint limits, but got ",
            values.size(), "."));
  }
  intrinsic::eigenmath::VectorNd limited_values{values};
  const double min_value{std::min(values(1), values(2)) / 2.0};
  limited_values(1) = min_value;
  limited_values(2) = min_value;
  return limited_values;
}

// Interpolate limits from given limits table using the TCP speed ratio.
intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> InterpolateLimits(
    absl::Span<const intrinsic::JointLimits> limits,
    const double tcp_speed_ratio) {
  const auto num_limit_values{limits.size()};
  if (num_limit_values < 2) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Too few limit values for limits interpolation (", limits.size(),
            " < ", 2, ")."));
  }

  size_t idx;
  if (tcp_speed_ratio < 1.0 / num_limit_values) {
    return intrinsic::JointLimits{limits.at(0)};
  } else if (tcp_speed_ratio < 1.0) {
    // Clamp `idx` to [1, num_limit_values - 1] because floating-point rounding
    // can produce `tcp_speed_ratio * num_limit_values < 1.0` even when
    // `tcp_speed_ratio >= 1.0 / num_limit_values` (e.g., `1.0 / 49.0 * 49`).
    idx = std::clamp<size_t>(
        static_cast<size_t>(std::floor(tcp_speed_ratio * num_limit_values)), 1,
        num_limit_values - 1);
  } else {
    // This results in an extrapolation of the limits between 95% and 100% speed
    // for desired TCP speeds over 100%.
    idx = num_limit_values - 1;
  }

  const intrinsic::JointLimits& lower_limits{limits.at(idx - 1)};
  const intrinsic::JointLimits& upper_limits{limits.at(idx)};
  const intrinsic::JointLimits limits_difference{
      DiffLimits(upper_limits, lower_limits)};

  const double lower_speed_ratio{static_cast<double>(idx) / num_limit_values};
  const double factor{(tcp_speed_ratio - lower_speed_ratio) * num_limit_values};
  const intrinsic::JointLimits scaled_limits{
      ScaleLimits(limits_difference, factor)};
  // Non-const so the return can move into RealtimeStatusOr<JointLimits>
  // (which only accepts an rvalue for non-trivially-copyable types).
  intrinsic::JointLimits interpolated_limits{
      AddLimits(lower_limits, scaled_limits)};
  if (!HasPositiveFiniteLimits(interpolated_limits)) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Computed limits are not positive and finite at TCP speed ratio ",
            tcp_speed_ratio, "."));
  }
  return interpolated_limits;
};

}  // namespace

intrinsic::JointLimits ScaleLimits(const intrinsic::JointLimits& limits,
                                   const double factor) {
  intrinsic::JointLimits out{limits};
  // No modifications are applied to minimum and maximum position.
  out.max_velocity = limits.max_velocity * factor;
  out.max_acceleration = limits.max_acceleration * factor;
  out.max_jerk = limits.max_jerk * factor;
  out.max_torque = limits.max_torque * factor;
  return out;
}

intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
SystemLimitsFromFanucLimits(
    absl::Span<const intrinsic::JointLimits> zero_payload_limits,
    absl::Span<const intrinsic::JointLimits> max_payload_limits,
    const double tcp_speed_ratio, const double payload_ratio) {
  if (zero_payload_limits.empty() || max_payload_limits.empty()) {
    return intrinsic::icon::InvalidArgumentError(
        "Zero and maximum payload limits must not be empty.");
  }
  if (zero_payload_limits.size() != max_payload_limits.size()) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Zero and maximum payload limits do not have the same size (",
            zero_payload_limits.size(), " != ", max_payload_limits.size(),
            ")"));
  }
  // The TCP speed can be slightly greater than the maximum TCP speed and we
  // will apply extrapolation in this case. The upper limit is mainly there for
  // sanity reasons.
  if (!std::isfinite(tcp_speed_ratio) || tcp_speed_ratio < 0.0 ||
      tcp_speed_ratio > 1.5) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "TCP speed ratio must be greater than 0 and should not be much "
            "greater than 1, but was ",
            tcp_speed_ratio));
  }
  if (!std::isfinite(payload_ratio) || payload_ratio < 0.0 ||
      payload_ratio > 1.0) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Payload ratio must be between 0 and 1, but was ", payload_ratio));
  }
  const auto num_joints{zero_payload_limits.front().size()};
  INTRINSIC_RT_RETURN_IF_ERROR(
      ValidateLimitTable(zero_payload_limits, num_joints));
  INTRINSIC_RT_RETURN_IF_ERROR(
      ValidateLimitTable(max_payload_limits, num_joints));

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const intrinsic::JointLimits zero_payload_limits_at_tcp_speed,
      InterpolateLimits(zero_payload_limits, tcp_speed_ratio));
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const intrinsic::JointLimits max_payload_limits_at_tcp_speed,
      InterpolateLimits(max_payload_limits, tcp_speed_ratio));

  const intrinsic::JointLimits limits_difference{DiffLimits(
      zero_payload_limits_at_tcp_speed, max_payload_limits_at_tcp_speed)};
  const intrinsic::JointLimits limits_with_payload{
      AddLimits(max_payload_limits_at_tcp_speed,
                ScaleLimits(limits_difference, 1.0 - payload_ratio))};

  intrinsic::JointLimits system_limits;
  INTRINSIC_RT_RETURN_IF_ERROR(
      system_limits.SetSize(limits_with_payload.size()));
  // FANUC limits read from the controller do not contain position limits.
  system_limits.SetUnlimited();
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      system_limits.max_velocity,
      LimitCoupledJoints(limits_with_payload.max_velocity *
                         kSystemLimitFactor));
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      system_limits.max_acceleration,
      LimitCoupledJoints(limits_with_payload.max_acceleration *
                         kSystemLimitFactor));
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      system_limits.max_jerk,
      LimitCoupledJoints(limits_with_payload.max_jerk * kSystemLimitFactor));
  if (!system_limits.IsValid() || !HasPositiveFiniteLimits(system_limits)) {
    return intrinsic::icon::InvalidArgumentError(
        "Computed system limits are not valid.");
  }
  return system_limits;
}

intrinsic::JointLimits ApplicationLimitsFromSystemLimits(
    const intrinsic::JointLimits& system_limits) {
  intrinsic::JointLimits application_limits{system_limits};
  application_limits.max_velocity =
      system_limits.max_velocity * kApplicationLimitFactor;
  application_limits.max_acceleration =
      system_limits.max_acceleration * kApplicationLimitFactor;
  application_limits.max_jerk =
      system_limits.max_jerk * kApplicationLimitFactor;
  return application_limits;
}

}  // namespace fanuc::stream_motion
