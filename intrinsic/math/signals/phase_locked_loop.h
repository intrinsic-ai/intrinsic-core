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
// system is a critically damped second order system. Using a better low pass
// filter could improve the performance.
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
//   PhaseLockedLoop pll(absl::Milliseconds(100), absl::ZeroDuration());
//   auto result = pll.Step(measured_shift);
//   ApplyCorrection(result.accumulated_cycle_shift);
class PhaseLockedLoop {
 public:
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
  // The gain is automatically set to `1.0 / (4 * time_constant_seconds)`,
  // providing a standard critically damped or slightly underdamped response
  // characteristic suitable for general synchronization tasks.
  static intrinsic::icon::RealtimeStatusOr<PhaseLockedLoop> Create(
      absl::Duration sampling_period, absl::Duration time_constant,
      absl::Duration desired_time_shift);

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

 private:
  // Constructs the PLL with specific tuning parameters.
  //
  // `sampling_period` is the expected time between Step() calls.
  // `time_constant` defines the response time of the loop. Larger values mean
  // slower tracking but better noise rejection (smoothing).
  // `filter_gain` is the proportional gain of the loop filter. Controls the
  // aggressiveness of the correction.
  // `desired_time_shift` is the target phase offset (setpoint).
  PhaseLockedLoop(absl::Duration sampling_period, absl::Duration time_constant,
                  double filter_gain, absl::Duration desired_time_shift);
  absl::Duration desired_time_shift_;

  // Coefficients for the velocity form
  double b_0_;
  double a_1_velocity_;

  // History states
  double u_k_1_;
  double e_k_1_;
  double e_k_2_;

  // Accumulation of all corrections.
  double accumulated_cycle_shift_;
};

}  // namespace icon
}  // namespace intrinsic

#endif  // INTRINSIC_MATH_SIGNALS_PHASE_LOCKED_LOOP_H_
