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

#include "intrinsic/icon/hardware_modules/fanuc/control_loop_synchronizer.h"

#include "absl/log/log.h"
#include "absl/synchronization/notification.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/math/signals/phase_locked_loop.h"
#include "intrinsic/util/thread/rt_thread.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"

namespace fanuc {
namespace {

// Maximum time to wait for the real-time threads to start and notify readiness.
const absl::Duration kThreadStartupTimeout = absl::Seconds(10);
// The time constant (tau) for the Phase-Locked Loop (PLL). Controls the speed
// of convergence.
const absl::Duration kPhaseShiftAlignmentGain = absl::Seconds(0.5);
// The polling interval when waiting for the phase shift to align within the
// desired tolerance.
const absl::Duration kPhaseAlignementPollDelay = absl::Milliseconds(100);
// The smoothing factor (alpha) for the exponential moving average filter
// applied to the measured phase difference.
constexpr double kFilteredPhaseDiffAlpha = 0.995;
// The number of initial loop iterations to ignore before recording cycle jitter
// metrics, allowing the PLL to settle.
constexpr size_t kLoopSettleIterations = 1000;

auto PhaseAlphaFilter(auto filtered_value, auto new_value) {
  return kFilteredPhaseDiffAlpha * filtered_value +
         (1.0 - kFilteredPhaseDiffAlpha) * new_value;
}

}  // namespace

ControlLoopSynchronizer::ControlLoopSynchronizer(
    std::function<intrinsic::icon::RealtimeStatus(
        intrinsic::icon::RealtimeStatus, std::optional<absl::Time>&)>
        read_motion_status,
    std::function<intrinsic::icon::RealtimeStatus(absl::Time)> tick_clock,
    std::function<absl::Time()> now,
    std::function<void(absl::Duration)> sleep_for,
    const intrinsic::ThreadOptions& thread_options,
    absl::Duration cycle_duration, absl::Duration desired_phase_shift)
    : read_motion_status_(std::move(read_motion_status)),
      tick_clock_(std::move(tick_clock)),
      now_(now),
      sleep_for_(sleep_for),
      thread_options_(thread_options),
      desired_phase_shift_(desired_phase_shift),
      cycle_duration_(cycle_duration) {}

ControlLoopSynchronizer::~ControlLoopSynchronizer() { StopAndReset(); }

absl::Status ControlLoopSynchronizer::LaunchThreads() {
  if (stream_motion_communication_thread_.joinable()) {
    return absl::FailedPreconditionError(
        "Communication thread is already running");
  }
  if (clock_ticking_thread_.joinable()) {
    return absl::FailedPreconditionError(
        "Clock ticking thread is already running");
  }
  std::shared_ptr<absl::Notification> com_thread_started =
      std::make_shared<absl::Notification>();
  auto com_thread_options = thread_options_;
  com_thread_options.SetName("com_loop");

  INTR_ASSIGN_OR_RETURN(
      stream_motion_communication_thread_,
      CreateRealtimeCapableThread(
          com_thread_options,
          [this, com_thread_started](intrinsic::StopToken stop_token) {
            INTRINSIC_RT_LOG(INFO)
                << "Communication thread running on CPU #" << sched_getcpu();

            com_thread_started->Notify();
            if (auto iterations_or = CommunicationThreadLoop(stop_token);
                !iterations_or.ok()) {
              INTRINSIC_RT_LOG(ERROR) << "Communication thread failed with: "
                                      << iterations_or.status().message();
            } else {
              INTRINSIC_RT_LOG(ERROR) << "Communication thread ran for "
                                      << *iterations_or << " iterations";
            }
          }));
  std::shared_ptr<absl::Notification> clock_thread_started =
      std::make_shared<absl::Notification>();
  auto clk_thread_options = thread_options_;
  clk_thread_options.SetName("clk_ctrl");
  INTR_ASSIGN_OR_RETURN(
      clock_ticking_thread_,
      CreateRealtimeCapableThread(
          clk_thread_options,
          [this, clock_thread_started](intrinsic::StopToken stop_token) {
            INTRINSIC_RT_LOG(INFO)
                << "Clock ticking thread running on CPU #" << sched_getcpu();
            clock_thread_started->Notify();
            if (auto status = ClockTickingThreadLoop(stop_token);
                !status.ok()) {
              LOG(ERROR) << "Clock ticking thread failed: " << status;
            } else {
              INTRINSIC_RT_LOG(INFO) << "Clock ticking thread finished.";
            }
          }));

  if (!com_thread_started->WaitForNotificationWithTimeout(
          kThreadStartupTimeout)) {
    return absl::InternalError("Failed to start communication thread");
  }
  if (!clock_thread_started->WaitForNotificationWithTimeout(
          kThreadStartupTimeout)) {
    return absl::InternalError("Failed to start clock ticking thread");
  }
  return absl::OkStatus();
}

void ControlLoopSynchronizer::StopAndReset() {
  // This will cancel all waiting operations.
  started_futex_.Close();
  // Request stop first, then join. Otherwise, the unit test cannot wait for the
  // other thread due to the fake clock.
  RequestStop();
  stream_motion_communication_thread_ = {};
  clock_ticking_thread_ = {};
  started_futex_ = intrinsic::icon::BinaryFutex();
  Reset();
}

intrinsic::icon::RealtimeStatusOr<size_t>
ControlLoopSynchronizer::CommunicationThreadLoop(
    intrinsic::StopToken stop_token) {
  // Variable to store a fault encountered in the communication loop to then
  // forward to the `read_motion_status` lambda.
  intrinsic::icon::RealtimeStatus active_fault;
  INTRINSIC_RT_RETURN_IF_ERROR(
      started_futex_.WaitFor(absl::InfiniteDuration()));

  // Decouple clock alignment from phase shift offset. The `PhaseLockedLoop`
  // handles frequency and phase synchronization to the external clock (we
  // pass in zero target phase shift duration to the PLL constructor below),
  // while the `desired_phase_shift_` is applied separately during the
  // control loop tick.
  // It is important to not have a large correction over time after connecting
  // to the remote cycle. EtherCAT does not like manipulating the clock so
  // much over a few thousand cycles. Therefore, we sync hard in the first
  // cycle and then stay synced to that.
  // The PLL lives for the whole thread so that its estimate of the clock rate
  // mismatch survives resyncs (see `ResetPhase()` below).
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      auto phase_locked_loop,
      intrinsic::icon::PhaseLockedLoop::Create(
          cycle_duration_, kPhaseShiftAlignmentGain, absl::ZeroDuration()));

  int64_t iteration = 0;
  INTRINSIC_RT_LOG_BACKOFF(INFO, false) << "Starting com RT loop";
  while (!stop_token.stop_requested()) {
    // Reset the value here since the clock loop watches for this variable to
    // become zero.
    initial_cycle_start_ns_ = 0;
    // Every (re)sync starts a new phase model: hard sync to the first packet
    // and a reset of the PLL's phase state (see below). The correction
    // accumulated by the previous session (~ clock rate mismatch x previous
    // run time, e.g. -0.5 s after 1 h at +138 ppm) does not belong to the new
    // model. Carrying it over turns into a phase step that the PLL and the
    // clock ticking thread have to slew out (ICON ticks with deadlines in the
    // past, or an ICON stall). Reset it after `initial_cycle_start_ns_` was
    // cleared and before it is set again, so the clock ticking thread never
    // combines the old start with the reset correction, nor the new start with
    // the old correction (see `ClockTickingThreadLoop()`).
    cycle_correction_ns_ = 0;
    // The PLL's drift estimate is kept, so the first corrections after the
    // resync already compensate the clock rate mismatch instead of re-learning
    // it (which takes about 16 s and up to about 200 us of phase error with the
    // default gain).
    phase_locked_loop.ResetPhase();
    std::optional<absl::Time> read_status_receive_time;
    // Wait to receive first package to avoid log spam after disconnect.
    INTRINSIC_RT_LOG_THROTTLED(INFO) << "Waiting for first packet.";
    while (!stop_token.stop_requested()) {
      intrinsic::icon::RealtimeStatus* tick_fault;
      if (tick_fault_.GetActiveBuffer(&tick_fault)) {
        if (!tick_fault->ok()) {
          active_fault =
              std::exchange(*tick_fault, intrinsic::icon::OkStatus());
        }
      }
      const auto read_status =
          read_motion_status_(active_fault, read_status_receive_time);
      active_fault = intrinsic::icon::OkStatus();
      if (read_status.ok()) {
        INTRINSIC_RT_LOG_THROTTLED(INFO)
            << "First packet received after startup/disconnect";
        break;
      } else {
        active_fault = read_status;
      }
    }

    if (!read_status_receive_time.has_value()) {
      INTRINSIC_RT_LOG_FIRST(WARNING)
          << "read_motion_status() did not provide the receive time - this can "
             "lead to inaccurate cycle phase estimation! Will measure time "
             "after read_motion_status() returns as fallback.";
    }
    auto filtered_phase_diff = absl::ZeroDuration();
    DurationMetrics cycle_jitter_metrics;
    auto measured_cycle_start = now_();
    iteration = 0;
    while (!stop_token.stop_requested()) {
      const auto now = read_status_receive_time.has_value()
                           ? *read_status_receive_time
                           : now_();
      last_udp_receive_time_ns_ = absl::ToUnixNanos(now);
      if (initial_cycle_start_ns_ == 0) {
        initial_cycle_start_ns_ = absl::ToUnixNanos(now);
      }

      const auto cycle_start =
          ComputeCycleStart(initial_cycle_start_ns_.load(),
                            cycle_correction_ns_.load(), iteration);
      const absl::Duration phase_shift = cycle_start - now;

      filtered_phase_diff = PhaseAlphaFilter(filtered_phase_diff, phase_shift);
      const intrinsic::icon::PhaseLockedLoop::Result shift =
          phase_locked_loop.Step(phase_shift);
      current_phase_shift_ns_ =
          absl::ToInt64Nanoseconds(filtered_phase_diff + desired_phase_shift_);
      cycle_correction_ns_ =
          cycle_correction_ns_ + absl::ToInt64Nanoseconds(shift.correction);
      const absl::Duration average_cycle_duration_deviation =
          (now - absl::FromUnixNanos(initial_cycle_start_ns_.load())) /
              iteration -
          cycle_duration_;
      clock_difference_per_cycle_ =
          absl::ToInt64Nanoseconds(average_cycle_duration_deviation);

      [&]() INTRINSIC_SUPPRESS_REALTIME_CHECK { sched_yield(); }();
      iteration++;
      const auto actual_cycle_end = now_();
      // Let it settle first before taking measurements.
      if (iteration > kLoopSettleIterations) {
        const auto actual_cycle_duration =
            actual_cycle_end - measured_cycle_start;
        const auto corrected_cycle_duration =
            cycle_duration_ +
            absl::Nanoseconds(correction_per_cycle_ns_.load());
        cycle_jitter_metrics.Update(absl::AbsDuration(
            actual_cycle_duration - corrected_cycle_duration));
        *communication_cycle_jitter_.GetFreeBuffer() = cycle_jitter_metrics;
        communication_cycle_jitter_.CommitFreeBuffer();
      }
      measured_cycle_start = actual_cycle_end;

      intrinsic::icon::RealtimeStatus* tick_fault;
      if (tick_fault_.GetActiveBuffer(&tick_fault)) {
        if (!tick_fault->ok()) {
          active_fault =
              std::exchange(*tick_fault, intrinsic::icon::OkStatus());
        }
      }
      const auto read_status =
          read_motion_status_(active_fault, read_status_receive_time);
      active_fault = intrinsic::icon::OkStatus();
      if (!read_status.ok()) {
        INTRINSIC_RT_LOG_THROTTLED(INFO)
            << "Iteration #" << iteration
            << " failed to read: " << absl::string_view(read_status.message())
            << ". Restarting communication loop.";
        active_fault = intrinsic::icon::RealtimeStatus(
            read_status.code(),
            intrinsic::icon::RealtimeStatus::StrCat("Failed to read status: ",
                                                    read_status.message()));
        break;
      }
    }
  }
  INTRINSIC_RT_LOG(INFO) << "Communication thread stopped.";
  return iteration;
}

intrinsic::icon::RealtimeStatus ControlLoopSynchronizer::ClockTickingThreadLoop(
    intrinsic::StopToken stop_token) {
  while (!stop_token.stop_requested()) {
    INTRINSIC_RT_LOG_BACKOFF(INFO, false) << "Starting clock pre-RT loop";
    int64_t iteration = 1;
    while (initial_cycle_start_ns_ == 0) {
      const auto cycle_end = now_() + cycle_duration_;
      if (auto tick_status = tick_clock_(cycle_end); !tick_status.ok()) {
        INTRINSIC_RT_LOG_THROTTLED(ERROR)
            << "Failed to tick clock: " << tick_status.ToString();
        *tick_fault_.GetFreeBuffer() = tick_status;
        tick_fault_.CommitFreeBuffer();
      }
      sleep_for_(cycle_end - now_());
      if (stop_token.stop_requested()) {
        return intrinsic::icon::OkStatus();
      }
    }
    DurationMetrics cycle_jitter_metrics;
    // Save state so that we know when it gets altered by the com thread.
    const auto local_initial_cycle_start_ns = initial_cycle_start_ns_.load();
    // The com thread may have reset the start time again after the wait loop
    // above saw it set. Wait for the next start instead of ticking with a zero
    // start time.
    if (local_initial_cycle_start_ns == 0) {
      continue;
    }
    INTRINSIC_RT_LOG_BACKOFF(INFO, false) << "Starting clock RT loop";

    auto cycle_start = now_();
    while (!stop_token.stop_requested()) {
      // Load the correction *before* checking for a reset: the communication
      // thread clears `initial_cycle_start_ns_` before `cycle_correction_ns_`
      // (both seq_cst). So if we already see the reset correction, the check
      // below sees a changed start time (zero or already the next one), and we
      // never tick with a mix of old start time and reset correction.
      const int64_t cycle_correction_ns = cycle_correction_ns_.load();
      if (local_initial_cycle_start_ns != initial_cycle_start_ns_) {
        INTRINSIC_RT_LOG_BACKOFF(INFO, false)
            << "Detected reset of com loop. Resetting clock loop";
        break;
      }
      // Cycle end is same as start.
      const auto cycle_end = ComputeCycleStart(local_initial_cycle_start_ns,
                                               cycle_correction_ns, iteration) +
                             desired_phase_shift_;
      if (auto tick_status = tick_clock_(cycle_end); !tick_status.ok()) {
        INTRINSIC_RT_LOG_THROTTLED(ERROR)
            << "Failed to tick clock: " << tick_status.ToString();
        *tick_fault_.GetFreeBuffer() = tick_status;
        tick_fault_.CommitFreeBuffer();
      }

      const auto sleep_duration = cycle_end - now_();
      // Use the snapshot taken above so that the metric is consistent with the
      // tick that was just scheduled.
      correction_per_cycle_ns_ = cycle_correction_ns / iteration;

      [&]() INTRINSIC_SUPPRESS_REALTIME_CHECK {
        if (sleep_duration > absl::ZeroDuration()) {
          const auto sleep_start = now_();
          sleep_for_(sleep_duration);
          const auto actual_sleep_duration = now_() - sleep_start;
          if (actual_sleep_duration >
              sleep_duration + absl::Milliseconds(0.1)) {
            // This likely means another RT thread wanted to run at the
            // same time or the IPC is not correctly configured for
            // realtime operation.
            INTRINSIC_RT_LOG_THROTTLED(WARNING)
                << "Sleep duration was more than 100us longer than commanded: "
                << actual_sleep_duration << " Commanded: " << sleep_duration
                << ".";
          }

        } else {
          // If we are late, we need to yield to the reader thread. Otherwise,
          // it could starve.
          sched_yield();
        }
      }();
      iteration++;
      const auto actual_cycle_end = now_();
      // Let it settle first before taking measurements.
      if (iteration > 1000) {
        const auto actual_cycle_duration = actual_cycle_end - cycle_start;
        const auto corrected_cycle_duration =
            cycle_duration_ +
            absl::Nanoseconds(correction_per_cycle_ns_.load());
        cycle_jitter_metrics.Update(absl::AbsDuration(
            actual_cycle_duration - corrected_cycle_duration));
        *clock_control_cycle_jitter_.GetFreeBuffer() = cycle_jitter_metrics;
        clock_control_cycle_jitter_.CommitFreeBuffer();
      }
      cycle_start = actual_cycle_end;
    }
  }

  return intrinsic::icon::OkStatus();
}

absl::Status ControlLoopSynchronizer::WaitForPhaseShiftAlignment(
    const absl::Duration precision, const absl::Duration timeout) const {
  const auto deadline = now_() + timeout;
  while (now_() < deadline) {
    auto phase_shift = CurrentPhaseShift();
    if (IsPhaseAligned(precision)) {
      LOG(INFO) << "Phase shift aligned to: " << phase_shift
                << " Desired: " << desired_phase_shift_;
      return absl::OkStatus();
    }
    LOG_EVERY_N_SEC(INFO, 0.3)
        << "Waiting for phase shift to align: " << phase_shift
        << " Desired: " << desired_phase_shift_;
    sleep_for_(kPhaseAlignementPollDelay);
  }
  const auto phase_shift = CurrentPhaseShift();
  return absl::DeadlineExceededError(absl::StrCat(
      "Failed to align phase shift within ", timeout, ". Current phase shift: ",
      phase_shift, " Desired: ", desired_phase_shift_));
}

}  // namespace fanuc
