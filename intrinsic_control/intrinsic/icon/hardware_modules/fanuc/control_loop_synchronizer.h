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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_CONTROL_LOOP_SYNCHRONIZER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_CONTROL_LOOP_SYNCHRONIZER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/duration_metrics.h"
#include "intrinsic/icon/interprocess/binary_futex.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"

namespace fanuc {

// This class synchronizes two control loops. It is intended for
// synchronizing an external high-frequency status update loop (e.g., UDP
// packets from a robot) with an internal lock-step control loop (e.g.,
// ICON). The implementation is completely decoupled from the actual clock
// making it testable on a non realtime system.
//
// Internal Workings:
// The synchronizer runs two concurrent real-time threads:
// 1. Communication Thread: Monitors the external source via
//    `read_motion_status`. It calculates the phase shift between the
//    external events and the internal cycle. This shift is fed into a
//    controller using the Phase-Locked Loop (PLL) algorithm to compute a
//    `cycle_correction`.
// 2. Control Thread: Triggers the internal control loop via `tick_clock`.
//    It adjusts its "tick" time based on the `cycle_correction` from the PLL,
//    effectively speeding up or slowing down to maintain the
//    `desired_phase_shift` relative to the external source.
//
// This architecture allows the system to handle significant network or
// processing jitter on the external loop without propagating it to the
// internal control clock.
class ControlLoopSynchronizer {
 public:
  // Constructor for ControlLoopSynchronizer.
  //
  // `read_motion_status`: Callback to read the external status. Can block, but
  // with a reasonable timeout, e.g. two times the cycle_duration. Blocking here
  // won't block ICON, but if it blocks for more than two times the cycle
  // duration it might screw up the PLL algorithm.
  // If an error is returned, the ControlLoopSynchronizer will cancel the
  // current control loop and wait for a new status packet to resync the control
  // loops.
  //   - RealtimeStatus: A fault reported by the ControlLoopSynchronizer to the
  //   user. If no fault happened, OkStatus() is passed in. Each fault will only
  //   be reported once.
  //   - `std::optional<absl::Time>&`: An output parameter where the function
  //     should write the timestamp of the received data if available.
  //   - Returns: `intrinsic::icon::RealtimeStatus` indicating success or
  //     failure of reading the status.
  //
  // `tick_clock`: Callback to trigger the internal control loop logic.
  //   - `absl::Time`: The target time for which the control loop tick is being
  //     executed. This allows the control loop to know the intended execution
  //     time, which might slightly differ from the actual current time due to
  //     scheduling jitter.
  //   - Returns: `intrinsic::icon::RealtimeStatus` indicating success or
  //     failure of the tick execution.
  //
  // `now`: Function to get the current time.
  //   - Returns: `absl::Time` representing the current time. Which clock this
  //   is totally up to the user, but needs to be consistent and in line with
  //   `sleep_for`.
  //
  // `sleep_for`: Function for high-precision sleeping.
  //   - `absl::Duration`: The duration to sleep for.
  //
  // `thread_options`: Configuration for the real-time threads (priority,
  //   affinity, etc.).
  // `cycle_duration`: The nominal duration of one control cycle.
  // `desired_phase_shift`: The target time offset between status reception and
  //    the control tick.
  ControlLoopSynchronizer(
      std::function<intrinsic::icon::RealtimeStatus(
          intrinsic::icon::RealtimeStatus, std::optional<absl::Time>&)>
          read_motion_status,
      std::function<intrinsic::icon::RealtimeStatus(absl::Time)> tick_clock,
      std::function<absl::Time()> now,
      std::function<void(absl::Duration)> sleep_for,
      const intrinsic::ThreadOptions& thread_options,
      absl::Duration cycle_duration, absl::Duration desired_phase_shift);

  ~ControlLoopSynchronizer();

  // Spawns the internal RT threads. Returns error if threads are already
  // running or if initialization fails.
  absl::Status LaunchThreads();

  // Triggers the threads to start active synchronization. The threads will
  // react in microseconds, i.e. the time it takes to schedule them.
  intrinsic::icon::RealtimeStatus Start() { return started_futex_.Post(); }

  // Checks if the phases between the communication and clock control thread
  // have the desired phase alignment with the tolerance of `precision`.
  bool IsPhaseAligned(absl::Duration precision) const {
    return absl::AbsDuration(CurrentPhaseShift() - desired_phase_shift_) <
           precision;
  }
  // Waits for the communication and clock control thread to align.
  absl::Status WaitForPhaseShiftAlignment(absl::Duration precision,
                                          absl::Duration timeout) const;

  // Signals threads to shut down and joins them. Then resets internal state.
  // Can be called multiple times in a row. `LaunchThreads()` can be called
  // afterwards again.
  void StopAndReset();
  // Signals threads to shutdown and returns immediately.
  void RequestStop() {
    stream_motion_communication_thread_.request_stop();
    clock_ticking_thread_.request_stop();
  };

  intrinsic::Thread& ComThread() { return stream_motion_communication_thread_; }
  intrinsic::Thread& ControlThread() { return clock_ticking_thread_; }

  // Time when the communication thread received its first status update and
  // started ticking.
  absl::Time InitialCycleStart() const {
    return absl::FromUnixNanos(initial_cycle_start_ns_);
  }

  // The current measured phase shift (error) between loops.
  absl::Duration CurrentPhaseShift() const {
    return absl::Nanoseconds(current_phase_shift_ns_.load());
  }

  // The measured clock drift per cycle between the local system and external
  // source.
  absl::Duration ClockDifferencePerCycle() const {
    return absl::Nanoseconds(clock_difference_per_cycle_.load());
  }

  // The total accumulated time adjustment applied to the control loop timing
  // since the last (re)synchronization with the external cycle.
  absl::Duration CycleCorrection() const {
    return absl::Nanoseconds(cycle_correction_ns_.load());
  }

  // The average of corrections over all cycles since the last
  // (re)synchronization. Converges a lot faster than
  // `ClockDifferencePerCycle()` in practice.
  absl::Duration CorrectionPerCycle() const {
    return absl::Nanoseconds(correction_per_cycle_ns_.load());
  }

  // Returns statistics about the clock control loop cycle jitter.
  DurationMetrics ClockControlCycleJitter() {
    DurationMetrics* val;
    clock_control_cycle_jitter_.GetActiveBuffer(&val);
    return *val;
  }

  // Returns statistics about the communication loop cycle jitter.
  DurationMetrics CommunicationCycleJitter() {
    DurationMetrics* val;
    communication_cycle_jitter_.GetActiveBuffer(&val);
    return *val;
  }

  // Calls the read motion status function object manually. `fault_reason` is
  // given to the `read_motion_status_` function to forward a fault from this
  // class to the user. `receive_time` contains the time the status was
  // received, if available.
  intrinsic::icon::RealtimeStatus ReadMotionStatus(
      intrinsic::icon::RealtimeStatus fault_reason,
      std::optional<absl::Time>& receive_time_opt) {
    return read_motion_status_(fault_reason, receive_time_opt);
  }

 private:
  // Main loop for the communication thread.
  // It periodically calls `read_motion_status_` to receive external status
  // updates and calculates the phase shift between the external source and
  // the internal cycle. This shift is used to update the `cycle_correction_ns_`
  // via PLL.
  // The first received packet sets `initial_cycle_start_ns_`, which signals
  // the `ClockTickingThreadLoop` to switch from its pre-synchronization phase
  // to the synchronized real-time loop.
  intrinsic::icon::RealtimeStatusOr<size_t> CommunicationThreadLoop(
      intrinsic::StopToken stop_token);

  // Main loop for the control/clock ticking thread.
  // It triggers the internal control loop by calling `tick_clock_`.
  //
  // Synchronization Phases:
  // 1. Pre-synchronization: Before the first external packet is received,
  //    it ticks the clock at a nominal rate based on the local system time.
  // 2. Synchronized: Once `initial_cycle_start_ns_` is set, it adjusts the
  //    tick times based on `cycle_correction_ns_` to align with the external
  //    source.
  //
  // Implications to Member Clock Pointers:
  // The `tick_clock_` callback typically interacts with a member clock pointer
  // (e.g., `realtime_clock_` in `FanucHardwareModule`). Because this loop runs
  // in a concurrent thread, it is critical that the synchronizer is stopped
  // (joining these threads) before any member clock pointers used in the
  // callbacks are destroyed or invalidated.
  intrinsic::icon::RealtimeStatus ClockTickingThreadLoop(
      intrinsic::StopToken stop_token);

  void Reset() {
    initial_cycle_start_ns_ = 0;
    cycle_correction_ns_ = 0;
    correction_per_cycle_ns_ = 0;
    clock_difference_per_cycle_ = 0;
    current_phase_shift_ns_ = 0;
    last_udp_receive_time_ns_ = 0;
    *tick_fault_.GetFreeBuffer() = intrinsic::icon::OkStatus();
    tick_fault_.CommitFreeBuffer();
  }

  // Computes the start of cycle `iteration` from a snapshot of the shared
  // synchronization state.
  absl::Time ComputeCycleStart(int64_t initial_cycle_start_ns,
                               int64_t cycle_correction_ns,
                               int64_t iteration) const {
    return absl::FromUnixNanos(initial_cycle_start_ns) +
           cycle_duration_ * iteration + absl::Nanoseconds(cycle_correction_ns);
  }

  intrinsic::icon::BinaryFutex started_futex_;
  std::function<intrinsic::icon::RealtimeStatus(intrinsic::icon::RealtimeStatus,
                                                std::optional<absl::Time>&)>
      read_motion_status_;
  std::function<intrinsic::icon::RealtimeStatus(absl::Time)> tick_clock_;
  std::function<absl::Time()> now_;
  std::function<void(absl::Duration)> sleep_for_;
  intrinsic::ThreadOptions thread_options_;
  absl::Duration desired_phase_shift_;
  absl::Duration cycle_duration_;
  intrinsic::Thread stream_motion_communication_thread_;
  intrinsic::Thread clock_ticking_thread_;
  // Synchronization and metrics variables
  std::atomic<int64_t> initial_cycle_start_ns_{0};
  static_assert(decltype(initial_cycle_start_ns_)::is_always_lock_free);
  std::atomic<int64_t> cycle_correction_ns_{0};
  std::atomic<int64_t> correction_per_cycle_ns_{0};
  std::atomic<int64_t> clock_difference_per_cycle_{0};
  std::atomic<int64_t> current_phase_shift_ns_{0};
  std::atomic<int64_t> last_udp_receive_time_ns_{0};

  intrinsic::AsyncBuffer<DurationMetrics> clock_control_cycle_jitter_;
  intrinsic::AsyncBuffer<DurationMetrics> communication_cycle_jitter_;
  // Buffer to communicate a fault from the tick_clock thread to the
  // communication thread, which then forwards it to the user via the
  // `read_motion_status_` callback.
  intrinsic::AsyncBuffer<intrinsic::icon::RealtimeStatus> tick_fault_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_CONTROL_LOOP_SYNCHRONIZER_H_
