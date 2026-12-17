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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_LIMIT_UTILS_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_LIMIT_UTILS_H_

#include "absl/types/span.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"

namespace fanuc::stream_motion {

// Different utility functions for working with the FANUC limits. Unlike all
// low-level FANUC packets, all functions use radians rather than degrees.

// Scales the limits for velocity, acceleration, jerk and torque according to
// result = factor*limits. The limits for position are not adjusted.
intrinsic::JointLimits ScaleLimits(const intrinsic::JointLimits& limits,
                                   const double factor);

// Computes the system limits from the given FANUC limits from the given limit
// tables at zero and maximum payload and the ratio between TCP speed at which
// the limits should be computed and maximum TCP speed, as well as the ratio of
// current to maximum payload. Returns the recommended system limits adjusted
// for the coupled joints (joints 2 and 3). Returns an `InvalidArgument` error
// if either table is empty, the tables have mismatched sizes, inconsistent
// joint counts or vector sizes, non-finite or non-positive
// velocity/acceleration/jerk limits, fewer than 3 joints,
// non-finite/out-of-range speed/payload ratios, or if extrapolation yields
// non-positive or invalid limits.
intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
SystemLimitsFromFanucLimits(
    absl::Span<const intrinsic::JointLimits> zero_payload_limits,
    absl::Span<const intrinsic::JointLimits> max_payload_limits,
    double tcp_speed_ratio, double payload_ratio);

// Computes the application limits from the given system limits by down-scaling
// velocity, acceleration and jerk by the same constant factor. Returns the
// recommended application limits.
intrinsic::JointLimits ApplicationLimitsFromSystemLimits(
    const intrinsic::JointLimits& system_limits);

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_LIMIT_UTILS_H_
