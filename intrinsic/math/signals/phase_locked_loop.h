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

#ifndef INTRINSIC_MATH_SIGNALS_PHASE_LOCKED_LOOP_H_
#define INTRINSIC_MATH_SIGNALS_PHASE_LOCKED_LOOP_H_

#include <optional>

#include "absl/time/time.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace intrinsic {
namespace icon {

// A discrete-time Phase-Locked Loop (PLL) implementation designed to
// synchronize a local clock or cycle to an external reference signal.
//
// Theory of Operation:
// --------------------
// This PLL operates by measuring the phase error between a desired time shift
// (setpoint) and the actual cycle shift (measured input). It uses a control
// loop to adjust the "velocity" (rate of change of the shift) to minimize this
// error over time.
// It has the following structure:
//                 ┌──────┐     ┌─────┐
// phase ──> O ──> │ G(s) │ --> │ K/s │ ─────>
//         - ^     └──────┘     └─────┘  │
//           │                           │
//           └───────────────────────────┘
// G(s) = 1 / (1 + Ts)
// T is the time constant and the gain K is computed from it to avoid
// oscillations. The PT1 element acts as a low pass filter and the overall
// system is a critically damped second order system as long as the integral
// action described below is disabled (it adds a `1 + 1 / (tau_i s)` block
// between G(s) and K/s). Using a better low pass filter could improve the
// performance.
// The filter coefficients are derived using the Bilinear Transform (Tustin's
// method) which requires the sampling period of the discrete system.
//
// The control mechanism is effectively a PI (Proportional-Integral) controller
// acting on the phase error, or equivalently, a lag-lead compensator in the
// phase domain. The implementation uses a "velocity form" IIR filter for
// stability and numerical robustness.
//
// Key Components:
// 1. Phase Detector: Implicitly calculates `error = desired - actual`.
// 2. Loop Filter: A digital filter that processes the error sequence to
//    determine the necessary frequency adjustment (velocity).
//    The filter transfer function is derived from continuous-time equivalents
//    mapped to discrete time.
// 3. NCO (Numerically Controlled Oscillator): Represented by the
//    accumulator `accumulated_cycle_shift_`, which integrates the velocity
//    output of the loop filter to produce the final phase output.
//
// Clock Drift Compensation (Integral Action):
// -------------------------------------------
// With the loop above alone, a constant rate mismatch between the local and
// the external clock (clock drift) can only be followed with a permanent phase
// error: the velocity needed to keep up with the drift has to be produced by a
// non-zero phase error (type I loop). To remove this error, the velocity
// output `u_p` of G(s) is additionally integrated and the result is added to
// the velocity:
//   u_i[k] = u_i[k-1] + (T_s / tau_i) * u_p[k]
//   u[k]   = u_p[k] + u_i[k]
// where `T_s` is the sampling period and `tau_i` the integral time constant.
// `u_i` converges to the clock drift per cycle, so the proportional path no
// longer needs a persistent error (type II loop).
// Note that `tau_i` is a time constant, not a gain: the integral gain per cycle
// is `T_s / tau_i`. A *longer* `tau_i` means *less* integral action, i.e.
// slower but better damped drift compensation. A shorter `tau_i` compensates
// drift faster but reduces the phase margin of the loop (more overshoot and
// oscillations, eventually instability). The default `tau_i = 8 * T` keeps a
// phase margin of about 50 degrees.
// The integral action also changes the step response: with it, phase steps
// overshoot (by about 30 % of the step) and settle with a time constant of
// about `6.9 * T` (dominant pole pair with damping 0.69), whereas the
// proportional loop alone is critically damped and settles without overshoot
// with a time constant of `2 * T`.
// `u_i` is bounded to +-`kMaxIntegralRate` (1500 ppm) of the sampling period,
// which is far above the rate mismatch of real clocks but limits the
// integrator windup (and thus the overshoot) during large phase transients.
//
// Usage:
// ------
// 1. Initialize with a `time_constant` (response speed) and
// `desired_time_shift`.
// 2. Call `Step()` periodically with the current measured cycle shift.
// 3. The `Step()` method returns:
//    - `accumulated_cycle_shift`: The estimated correct phase/shift.
//    - `correction`: The incremental adjustment applied this step (velocity).
//
// Example:
//   INTRINSIC_RT_ASSIGN_OR_RETURN(
//       PhaseLockedLoop pll,
//       PhaseLockedLoop::Create(/*sampling_period=*/absl::Milliseconds(4),
//                               /*time_constant=*/absl::Milliseconds(100),
//                               /*desired_time_shift=*/absl::ZeroDuration()));
//   auto result = pll.Step(measured_shift);
//   ApplyCorrection(result.accumulated_cycle_shift);
class PhaseLockedLoop {
 public:
  // Default upper bound for the magnitude of the integral state relative to the
  // sampling period (used as the default `max_integral_rate` in `Create()`),
  // i.e. the largest clock rate mismatch the integral action compensates:
  // 1500 ppm. It has to cover the mismatch of the clock crystals
  // (within +-200 ppm) plus the frequency slewing of a clock discipline such as
  // NTP (our maxslewrate is set to 1000ppm), so normal operation is unaffected.
  // The bound limits the integrator windup during large phase transients: with
  // `time_constant = 100 ms` and `sampling_period = 4 ms` a 100 ms phase jump
  // from steady state overshoots by about 29.6 ms without the bound and by
  // 0.50 ms with it, while a 1 ms jump from steady state (about 0.30 ms
  // overshoot, peak `u_i` of 3.7 us) and a drift of 100 ppm are unaffected. A
  // mismatch above the bound degrades gracefully: the excess is handled by the
  // proportional loop alone, with its permanent phase error of
  // `4 * time_constant * excess_drift_per_cycle / sampling_period`.
  static constexpr double kMaxIntegralRate = 1.5e-3;

  // Output structure containing the PLL state after a step.
  struct Result {
    // The accumulated phase shift. This is the "locked" signal output,
    // representing the best estimate of the true shift.
    absl::Duration accumulated_cycle_shift;

    // The incremental correction applied in this specific step.
    // Represents the "velocity" or frequency offset of the loop.
    absl::Duration correction;
  };

  // Creates a PLL with a default derived filter gain.
  //
  // The gain is automatically set to `1.0 / (4 * time_constant_seconds)`. With
  // the integral action disabled this yields a critically damped second order
  // loop that follows phase steps without overshoot (time constant
  // `2 * time_constant`). With the default integral action the loop is a type
  // II loop whose dominant pole pair has a damping of 0.69: phase steps
  // overshoot by about 30 % and settle with a time constant of about
  // `6.9 * time_constant` (see "Clock Drift Compensation" above).
  //
  // `integral_time_constant` is the time constant `tau_i` of the integral
  // action that compensates clock drift (see "Clock Drift Compensation" above).
  // It is a time constant, not a gain: the integral gain per cycle is
  // `sampling_period / tau_i`. A longer duration means less integral action
  // (slower but better damped drift compensation). A shorter duration
  // compensates drift faster but reduces the phase margin (more overshoot,
  // eventually instability). Must be positive and larger than
  // `time_constant + sampling_period`: the continuous-time loop is unstable for
  // `tau_i <= time_constant` (Routh-Hurwitz criterion on the closed-loop
  // characteristic polynomial), and for practical `time_constant >=
  // sampling_period` ratios the sampled loop is unstable up to about
  // `time_constant + 0.75 * sampling_period`. For smaller `time_constant`
  // values (e.g. `0.6 ms` at `sampling_period = 4 ms`) even the proportional
  // loop is unstable. `Create()` rejects
  // `tau_i <= time_constant + sampling_period` with an `InvalidArgumentError`,
  // also for the default (i.e. for `time_constant <= sampling_period / 7`).
  // This is only a safety net; keep `tau_i >= 4 * time_constant` (phase margin
  // of about 34 degrees at 4, 50 degrees at the default 8).
  // - `std::nullopt` (default): `8 * time_constant`, which keeps a phase margin
  //   of about 50 degrees.
  // - `absl::InfiniteDuration()`: zero integral gain, i.e. the integral action
  //   is disabled. A constant clock drift then leaves a permanent phase error
  //   of `4 * time_constant * drift_per_cycle / sampling_period`.
  // `max_integral_rate` is the upper bound on `|u_i_| / sampling_period` (the
  // largest clock rate mismatch the integral action compensates). Defaults to
  // `kMaxIntegralRate` (1500 ppm). `0.0` clamps `u_i_` to zero; `+infinity`
  // disables clamping; negative values and `NaN` are rejected with
  // `InvalidArgumentError`. For finite bounds, a larger rate mismatch is only
  // compensated up to the bound, and the excess leaves the permanent phase
  // error of the proportional loop (formula above).
  static intrinsic::icon::RealtimeStatusOr<PhaseLockedLoop> Create(
      absl::Duration sampling_period, absl::Duration time_constant,
      absl::Duration desired_time_shift,
      std::optional<absl::Duration> integral_time_constant = std::nullopt,
      double max_integral_rate = kMaxIntegralRate);

  // The effective integral time constant `tau_i`: `8 * time_constant` when
  // `std::nullopt` was passed to `Create()`, `absl::InfiniteDuration()` when
  // the integral action is disabled, or the explicit duration passed to
  // `Create()`. This is a time constant, not a gain: a longer duration means
  // less integral gain (`sampling_period / tau_i`), see `Create()`.
  absl::Duration IntegralTimeConstant() const {
    return effective_integral_time_constant_;
  }

  // Updates the target phase offset dynamically.
  // Useful if the synchronization target changes during operation.
  void SetDesiredTimeShift(absl::Duration desired_time_shift) {
    desired_time_shift_ = desired_time_shift;
  }

  // Advances the PLL by one time step.
  //
  // `cycle_shift` is the measured input signal (e.g., timestamp difference or
  // phase offset) for the current cycle.
  // Returns the updated PLL state (total shift and instantaneous correction).
  Result Step(absl::Duration cycle_shift);

  // Resets the phase-related state after the external phase reference was
  // re-acquired (e.g. a hard re-synchronization to a new first packet): the
  // state of the proportional loop filter and the accumulated cycle shift
  // (`Result::accumulated_cycle_shift` restarts from zero).
  // Keeps the integral state, i.e. the estimated clock drift per cycle. The
  // drift is a property of the two clocks and does not change on a reconnect,
  // so the next corrections already contain it and it does not have to be
  // re-learned. Re-learning would take several integral time constants and
  // cause a phase error of up to about
  // `3 * time_constant * drift_per_cycle / sampling_period`.
  void ResetPhase();

 private:
  // Constructs the PLL with specific tuning parameters.
  //
  // `sampling_period` is the expected time between Step() calls.
  // `time_constant` defines the response time of the loop. Larger values mean
  // slower tracking but better noise rejection (smoothing).
  // `filter_gain` is the proportional gain of the loop filter. Controls the
  // aggressiveness of the correction.
  // `desired_time_shift` is the target phase offset (setpoint).
  // `effective_integral_time_constant` is the resolved integral time constant
  // `tau_i` (default `8 * time_constant` already expanded;
  // `absl::InfiniteDuration()` disables the integral action), see `Create()`.
  // `max_integral_rate` is the upper bound on `|u_i_| / sampling_period` (`0.0`
  // clamps `u_i_` to zero; `+infinity` disables clamping), see `Create()`.
  PhaseLockedLoop(absl::Duration sampling_period, absl::Duration time_constant,
                  double filter_gain, absl::Duration desired_time_shift,
                  absl::Duration effective_integral_time_constant,
                  double max_integral_rate);
  absl::Duration desired_time_shift_;

  // The effective integral time constant `tau_i` (with the default
  // `8 * time_constant` already expanded; `absl::InfiniteDuration()` when
  // disabled). Only kept for `IntegralTimeConstant()`; the effective integral
  // gain is `k_i_`.
  absl::Duration effective_integral_time_constant_;

  // Coefficients for the velocity form
  double b_0_;
  double a_1_velocity_;
  // Integral gain per cycle, `sampling_period / tau_i`. A longer integral time
  // constant means a smaller gain. Zero if the integral action is disabled.
  double k_i_;
  // Bound for the magnitude of the integral state `u_i_` in seconds per cycle:
  // `max_integral_rate * sampling_period`, i.e. the largest clock drift per
  // cycle the integral action compensates.
  double max_integral_velocity_;

  // History states
  double u_k_1_;
  // Integral velocity output (estimated clock drift per cycle). Kept by
  // `ResetPhase()`, bounded to `+-max_integral_velocity_`.
  double u_i_;
  double e_k_1_;
  double e_k_2_;

  // Accumulation of all corrections.
  double accumulated_cycle_shift_;
};

}  // namespace icon
}  // namespace intrinsic

#endif  // INTRINSIC_MATH_SIGNALS_PHASE_LOCKED_LOOP_H_
