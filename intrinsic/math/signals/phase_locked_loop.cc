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

#include "intrinsic/math/signals/phase_locked_loop.h"

#include "absl/time/time.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace intrinsic::icon {

intrinsic::icon::RealtimeStatusOr<PhaseLockedLoop> PhaseLockedLoop::Create(
    const absl::Duration sampling_period, const absl::Duration time_constant,
    const absl::Duration desired_time_shift) {
  if (sampling_period <= absl::ZeroDuration()) {
    return InvalidArgumentError("Sampling period must be positive.");
  }
  if (time_constant <= absl::ZeroDuration()) {
    return InvalidArgumentError("Time constant must be positive.");
  }
  const double critically_damped_filter_gain =
      1.0 / (4 * absl::ToDoubleSeconds(time_constant));
  return PhaseLockedLoop(sampling_period, time_constant,
                         critically_damped_filter_gain, desired_time_shift);
}

PhaseLockedLoop::PhaseLockedLoop(const absl::Duration sampling_period,
                                 const absl::Duration time_constant,
                                 const double filter_gain,
                                 const absl::Duration desired_time_shift)
    : desired_time_shift_(desired_time_shift), accumulated_cycle_shift_(0) {
  const double time_constant_s = absl::ToDoubleSeconds(time_constant);
  const double T_s = absl::ToDoubleSeconds(sampling_period);

  // Compute filter coefficients derived from the continuous-time transfer
  // function mapped to the discrete domain using the Bilinear Transform.
  //
  // The open-loop transfer function is L(s) = K / (s * (1 + tau * s)).
  // Applying the Bilinear Transform s = (2/T_s) * (1 - z^-1) / (1 + z^-1)
  // results in a discrete filter for the incremental form (instead of storing
  // the absolute values, which can grow indefinitely).
  const double denominator = 2.0 * (2.0 * time_constant_s + T_s);

  b_0_ = (filter_gain * T_s * T_s) / denominator;

  a_1_velocity_ = (2.0 * time_constant_s - T_s) / (2.0 * time_constant_s + T_s);

  // Initialize history states to zero (assuming start from rest).
  u_k_1_ = 0.0;  // Previous velocity output
  e_k_1_ = 0.0;  // Previous error input (k-1)
  e_k_2_ = 0.0;  // Error input from two steps ago (k-2)
}

PhaseLockedLoop::Result PhaseLockedLoop::Step(
    const absl::Duration cycle_shift) {
  // 1. Calculate Phase Error (Input)
  // The error is the difference between the desired setpoint and the
  // measured input. This acts as the "Phase Detector" in the PLL loop.
  const double phase_error_s =
      absl::ToDoubleSeconds(desired_time_shift_ - cycle_shift);

  // 2. Calculate Velocity (Filter Output)
  // This step implements the "Loop Filter". It processes the error sequence
  // to produce a control signal 'u_k'.
  //
  // 'u_k' represents the incremental correction or "velocity" (rate of change)
  // to be applied to the phase.
  //
  // The difference equation is:
  // u[k] = a_1 * u[k-1] + b_0 * e[k] + b_1 * e[k-1] + b_2 * e[k-2]
  //
  // This form (velocity algorithm) is advantageous because it avoids
  // integral windup issues if we were to clamp the output, and it handles
  // floating-point precision better by keeping the dynamic range small
  // before accumulation.
  const double u_k =
      a_1_velocity_ * u_k_1_ + b_0_ * (phase_error_s + 2.0 * e_k_1_ + e_k_2_);

  // 3. Update History States
  // Shift the history buffer for the next time step.
  e_k_2_ = e_k_1_;
  e_k_1_ = phase_error_s;
  u_k_1_ = u_k;

  // 4. Update Phase (NCO / Integrator)
  // This step mimics the "Numerically Controlled Oscillator" (NCO).
  // We integrate the velocity 'u_k' to get the total position/phase.
  accumulated_cycle_shift_ += u_k;

  return {.accumulated_cycle_shift = absl::Seconds(accumulated_cycle_shift_),
          .correction = absl::Seconds(u_k)};
}

}  // namespace intrinsic::icon
