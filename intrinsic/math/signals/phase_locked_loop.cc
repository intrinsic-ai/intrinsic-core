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

#include <algorithm>
#include <optional>

#include "absl/time/time.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace intrinsic::icon {
namespace {

// Ratio between the integral time constant and the time constant of the loop
// filter used when no integral time constant is given: tau_i = 8 * tau.
// The factor is chosen so that, together with the proportional gain
// K = 1 / (4 * tau) of the loop filter, the loop keeps a phase margin of about
// 50 degrees (dominant closed-loop pole pair with a damping of 0.69). Constant
// clock drift is then eliminated with zero steady-state phase error. A smaller
// factor compensates drift faster but reduces the phase margin (more overshoot
// and oscillations):
//   tau_i = 2 * tau:   16.5 degrees
//   tau_i = 4 * tau:   34 degrees
//   tau_i = 8 * tau:   50 degrees (this default)
//   tau_i = 16 * tau:  62 degrees
//   disabled:          76 degrees (proportional loop alone)
// The continuous-time loop is unstable for tau_i <= tau (Routh-Hurwitz
// criterion on the closed-loop characteristic polynomial
// tau_i * tau * s^3 + tau_i * s^2 + K * tau_i * s + K). The sampled loop
// (Tustin loop filter plus the one cycle delay of the accumulator) is unstable
// up to about tau + 0.75 * T_s. Create() rejects tau_i <= tau + T_s, which is a
// sufficient bound for all practical T_s / tau ratios, but only a safety net:
// such values are far outside the recommended range of tau_i >= 4 * tau.
constexpr double kDefaultIntegralTimeConstantFactor = 8.0;

// Returns the integral time constant that is actually used: the given one, or
// the default kDefaultIntegralTimeConstantFactor * time_constant if none is
// given.
absl::Duration EffectiveIntegralTimeConstant(
    const absl::Duration time_constant,
    const std::optional<absl::Duration> integral_time_constant) {
  return integral_time_constant.value_or(time_constant *
                                         kDefaultIntegralTimeConstantFactor);
}

}  // namespace

intrinsic::icon::RealtimeStatusOr<PhaseLockedLoop> PhaseLockedLoop::Create(
    const absl::Duration sampling_period, const absl::Duration time_constant,
    const absl::Duration desired_time_shift,
    const std::optional<absl::Duration> integral_time_constant,
    const double max_integral_rate) {
  if (sampling_period <= absl::ZeroDuration()) {
    return InvalidArgumentError("Sampling period must be positive.");
  }
  if (time_constant <= absl::ZeroDuration()) {
    return InvalidArgumentError("Time constant must be positive.");
  }
  if (integral_time_constant.has_value() &&
      *integral_time_constant <= absl::ZeroDuration()) {
    return InvalidArgumentError("Integral time constant must be positive.");
  }
  // The sampled loop is unstable for tau_i <= tau + T_s (see
  // kDefaultIntegralTimeConstantFactor). This also covers the default
  // tau_i = 8 * tau, which violates the bound for tau <= T_s / 7. An infinite
  // integral time constant disables the integral action and passes this check.
  const absl::Duration effective_integral_time_constant =
      EffectiveIntegralTimeConstant(time_constant, integral_time_constant);
  if (effective_integral_time_constant <= time_constant + sampling_period) {
    return InvalidArgumentError(
        "Integral time constant must be larger than the time constant plus "
        "the sampling period, the loop is unstable otherwise.");
  }
  // Negating the comparison rejects both negative values and NaN while
  // accepting 0.0 and +infinity (which disables clamping).
  if (!(max_integral_rate >= 0.0)) {
    return InvalidArgumentError(
        "Max integral rate must be non-negative (or +infinity to disable "
        "clamping).");
  }
  const double proportional_filter_gain =
      1.0 / (4 * absl::ToDoubleSeconds(time_constant));
  return PhaseLockedLoop(sampling_period, time_constant,
                         proportional_filter_gain, desired_time_shift,
                         effective_integral_time_constant, max_integral_rate);
}

PhaseLockedLoop::PhaseLockedLoop(
    const absl::Duration sampling_period, const absl::Duration time_constant,
    const double filter_gain, const absl::Duration desired_time_shift,
    const absl::Duration effective_integral_time_constant,
    const double max_integral_rate)
    : desired_time_shift_(desired_time_shift),
      effective_integral_time_constant_(effective_integral_time_constant) {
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

  // The integral time constant tau_i is converted into the per-cycle gain
  // k_i = T_s / tau_i of the discrete integrator (see Step()), i.e. a longer
  // time constant means a smaller gain. An infinite time constant disables the
  // integral action.
  if (effective_integral_time_constant == absl::InfiniteDuration()) {
    k_i_ = 0.0;
  } else {
    k_i_ = T_s / absl::ToDoubleSeconds(effective_integral_time_constant);
  }
  max_integral_velocity_ = max_integral_rate * T_s;

  // Initialize all states to zero (assuming start from rest). The integral
  // state is the only one not covered by ResetPhase().
  u_i_ = 0.0;  // Integral velocity output (estimated clock drift per cycle)
  ResetPhase();
}

void PhaseLockedLoop::ResetPhase() {
  u_k_1_ = 0.0;  // Previous proportional velocity output
  e_k_1_ = 0.0;  // Previous error input (k-1)
  e_k_2_ = 0.0;  // Error input from two steps ago (k-2)
  accumulated_cycle_shift_ = 0.0;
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
  // to produce the proportional velocity 'u_p'.
  //
  // 'u_p' represents the incremental correction or "velocity" (rate of change)
  // to be applied to the phase. The full velocity 'u_k = u_p + u_i' is formed
  // below.
  //
  // The difference equation is:
  // u_p[k] = a_1 * u_p[k-1] + b_0 * e[k] + b_1 * e[k-1] + b_2 * e[k-2]
  //
  // This form (velocity algorithm) is advantageous for the proportional path
  // because it avoids integral windup issues if we were to clamp the output,
  // and it handles floating-point precision better by keeping the dynamic
  // range small before accumulation.
  const double u_p =
      a_1_velocity_ * u_k_1_ + b_0_ * (phase_error_s + 2.0 * e_k_1_ + e_k_2_);
  // Integral action: 'u_i' integrates the proportional velocity with the gain
  // k_i = T_s / tau_i and converges to the clock drift per cycle. Adding it to
  // the velocity lets the loop follow a constant drift without a persistent
  // phase error (see class comment). 'u_i' is bounded to
  // +-max_integral_velocity_ (see kMaxIntegralRate) to limit the integrator
  // windup during large phase transients.
  u_i_ += k_i_ * u_p;
  u_i_ = std::clamp(u_i_, -max_integral_velocity_, max_integral_velocity_);
  const double u_k = u_p + u_i_;

  // 3. Update History States
  // Shift the history buffer for the next time step.
  e_k_2_ = e_k_1_;
  e_k_1_ = phase_error_s;
  u_k_1_ = u_p;

  // 4. Update Phase (NCO / Integrator)
  // This step mimics the "Numerically Controlled Oscillator" (NCO).
  // We integrate the velocity 'u_k' to get the total position/phase.
  accumulated_cycle_shift_ += u_k;

  return {.accumulated_cycle_shift = absl::Seconds(accumulated_cycle_shift_),
          .correction = absl::Seconds(u_k)};
}

}  // namespace intrinsic::icon
