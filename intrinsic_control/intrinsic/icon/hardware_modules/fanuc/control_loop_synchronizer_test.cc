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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/icon/testing/fake_lockstep_clock.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/platform/common/buffers/rt_queue.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/thread_options.h"

namespace fanuc {
namespace {

constexpr absl::Duration kTickDuration = absl::Microseconds(250);

class ControlLoopSynchronizerTest : public ::testing::Test {
 public:
  ControlLoopSynchronizerTest() {}

  void SetUp() override {
    RegisterClocks();
    const auto read_func = [this](intrinsic::icon::RealtimeStatus,
                                  std::optional<absl::Time>& read_time)
        -> intrinsic::icon::RealtimeStatus {
      com_clock_->SleepFor(cycle_duration_);
      read_time = fake_clock_registry_.Now();
      ++read_count_;
      return intrinsic::icon::OkStatus();
    };

    const auto tick_func =
        [this](absl::Time) -> intrinsic::icon::RealtimeStatus {
      control_clock_->SleepFor(kTickDuration);
      ++tick_count_;
      return intrinsic::icon::OkStatus();
    };
    intrinsic::ThreadOptions thread_options;
    synchronizer_ = std::make_unique<ControlLoopSynchronizer>(
        read_func, tick_func,
        /*now=*/[this]() -> absl::Time { return fake_clock_registry_.Now(); },
        /*sleep_for=*/[this](absl::Duration d) { control_clock_->SleepFor(d); },
        thread_options, cycle_duration_, desired_phase_shift_);
  }

  // Registers the fake clocks and initializes the member clock pointers
  // (com_clock_, control_clock_, test_observer_) to point to the newly
  // registered clocks.
  void RegisterClocks() {
    clocks_.clear();
    clocks_.reserve(3);
    ASSERT_OK_AND_ASSIGN(auto com, fake_clock_registry_.Register("com_thread"));
    clocks_.emplace_back(
        std::make_shared<FakeLockstepClockRegistry::FakeClock>(std::move(com)));
    com_clock_ = clocks_.back();

    ASSERT_OK_AND_ASSIGN(auto control,
                         fake_clock_registry_.Register("control_thread"));
    clocks_.emplace_back(std::make_shared<FakeLockstepClockRegistry::FakeClock>(
        std::move(control)));
    control_clock_ = clocks_.back();

    ASSERT_OK_AND_ASSIGN(auto observer,
                         fake_clock_registry_.Register("test_observer"));
    clocks_.emplace_back(std::make_shared<FakeLockstepClockRegistry::FakeClock>(
        std::move(observer)));
    test_observer_ = clocks_.back();
  }

  // Unregisters the fake clocks. The clock pointers remain valid.
  void UnregisterClocks() {
    ASSERT_OK(fake_clock_registry_.Unregister("test_observer"));
    ASSERT_OK(fake_clock_registry_.Unregister("control_thread"));
    ASSERT_OK(fake_clock_registry_.Unregister("com_thread"));
  }
  void TearDown() override {
    synchronizer_.reset();
    UnregisterClocks();
  }

  absl::Duration cycle_duration_ = absl::Milliseconds(4);
  absl::Duration desired_phase_shift_ = absl::Milliseconds(1);
  FakeLockstepClockRegistry fake_clock_registry_;
  std::shared_ptr<FakeLockstepClockRegistry::FakeClock> com_clock_ = nullptr;
  std::shared_ptr<FakeLockstepClockRegistry::FakeClock> control_clock_ =
      nullptr;
  std::shared_ptr<FakeLockstepClockRegistry::FakeClock> test_observer_ =
      nullptr;
  std::vector<std::shared_ptr<FakeLockstepClockRegistry::FakeClock>> clocks_;
  std::atomic<bool> activated_ = false;
  std::atomic<int> read_count_ = 0;
  std::atomic<int> tick_count_ = 0;
  std::unique_ptr<ControlLoopSynchronizer> synchronizer_;
};

TEST_F(ControlLoopSynchronizerTest, CanRelaunchThreadsAfterStopAndReset) {
  for (int i = 0; i < 2; ++i) {
    ASSERT_OK(synchronizer_->LaunchThreads());
    ASSERT_OK(synchronizer_->Start());

    // Run for a few cycles
    test_observer_->SleepFor(cycle_duration_ * 10);

    EXPECT_GT(read_count_.load(), 0);
    EXPECT_GT(tick_count_.load(), 0);

    // Stop and Reset
    synchronizer_->StopAndReset();
    UnregisterClocks();
    RegisterClocks();
  }
}

TEST_F(ControlLoopSynchronizerTest, RestartCommunicationLoopOnReadFailure) {
  std::atomic<bool> fail_read = false;

  // We need to override the read_func set up in SetUp() to support failure
  // injection.
  const auto read_func = [this, &fail_read](
                             intrinsic::icon::RealtimeStatus,
                             std::optional<absl::Time>& read_time)
      -> intrinsic::icon::RealtimeStatus {
    com_clock_->SleepFor(cycle_duration_);
    if (fail_read) {
      return intrinsic::icon::InternalError("Failed to read");
    }
    read_time = fake_clock_registry_.Now();
    ++read_count_;
    return intrinsic::icon::OkStatus();
  };

  intrinsic::ThreadOptions thread_options;
  const auto tick_func = [this](absl::Time) -> intrinsic::icon::RealtimeStatus {
    control_clock_->SleepFor(kTickDuration);
    ++tick_count_;
    return intrinsic::icon::OkStatus();
  };
  // Re-create the synchronizer with the new read_func
  synchronizer_ = std::make_unique<ControlLoopSynchronizer>(
      read_func, tick_func,
      /*now=*/[this]() -> absl::Time { return fake_clock_registry_.Now(); },
      /*sleep_for=*/[this](absl::Duration d) { control_clock_->SleepFor(d); },
      thread_options, cycle_duration_, desired_phase_shift_);

  ASSERT_OK(synchronizer_->LaunchThreads());
  ASSERT_OK(synchronizer_->Start());

  // Run successfully for a bit
  test_observer_->SleepFor(cycle_duration_ * 10000);
  EXPECT_GT(read_count_.load(), 0);
  EXPECT_NEAR(absl::ToDoubleMicroseconds(synchronizer_->CurrentPhaseShift()),
              absl::ToDoubleMicroseconds(desired_phase_shift_), 10);
  // Inject failure
  fail_read = true;
  const int initial_reads = read_count_.load();
  test_observer_->SleepFor(cycle_duration_ * 1000);
  EXPECT_EQ(read_count_.load(), initial_reads);

  // Recovery
  fail_read = false;
  test_observer_->SleepFor(cycle_duration_ * 1000);
  EXPECT_GT(read_count_.load(), initial_reads);
  EXPECT_NEAR(absl::ToDoubleMicroseconds(synchronizer_->CurrentPhaseShift()),
              absl::ToDoubleMicroseconds(desired_phase_shift_), 10);

  // Reset before the lambdas captured variables go out of scope
  synchronizer_.reset();
}

// Verifies that the integral action of the PLL compensates a constant clock
// rate mismatch between the external cycle and the local clock: the loop
// settles with zero phase error instead of the permanent error of
// 4 * 500 ms * 100 ppm = 200 us that a proportional-only loop would leave.
TEST_F(ControlLoopSynchronizerTest, CompensatesClockDrift) {
  // The external cycle is 100 ppm shorter than the nominal cycle duration.
  constexpr double kClockRateMismatch = 100.0e-6;
  // 40 s of simulated time. With the default time constant of 500 ms the drift
  // transient of the PLL has settled after about 16 s.
  constexpr int kNumCycles = 10000;
  // Tolerance for the phase error (with integral action the residual is below
  // 1 us).
  constexpr absl::Duration kPhaseErrorTolerance = absl::Microseconds(20);
  // Relative tolerance for the accumulated cycle correction (measured: 0.01 %
  // off with integral action).
  constexpr double kRelativeCorrectionTolerance = 0.01;

  // We need to override the read_func set up in SetUp() to simulate the
  // shorter external cycle.
  const auto read_func = [this](intrinsic::icon::RealtimeStatus,
                                std::optional<absl::Time>& read_time)
      -> intrinsic::icon::RealtimeStatus {
    com_clock_->SleepFor(cycle_duration_ * (1.0 - kClockRateMismatch));
    read_time = fake_clock_registry_.Now();
    return intrinsic::icon::OkStatus();
  };

  const intrinsic::ThreadOptions thread_options;
  const auto tick_func = [this](absl::Time) -> intrinsic::icon::RealtimeStatus {
    control_clock_->SleepFor(kTickDuration);
    return intrinsic::icon::OkStatus();
  };
  // Re-create the synchronizer with the new read_func.
  synchronizer_ = std::make_unique<ControlLoopSynchronizer>(
      read_func, tick_func,
      /*now=*/[this]() -> absl::Time { return fake_clock_registry_.Now(); },
      /*sleep_for=*/[this](absl::Duration d) { control_clock_->SleepFor(d); },
      thread_options, cycle_duration_, desired_phase_shift_);

  ASSERT_OK(synchronizer_->LaunchThreads());
  ASSERT_OK(synchronizer_->Start());

  test_observer_->SleepFor(cycle_duration_ * kNumCycles);

  const absl::Duration phase_error =
      synchronizer_->CurrentPhaseShift() - desired_phase_shift_;
  EXPECT_LT(absl::AbsDuration(phase_error), kPhaseErrorTolerance)
      << "Phase error: " << phase_error;
  // To keep up with the shorter external cycle, the control loop has to run
  // faster, i.e. the accumulated correction is negative and amounts to the
  // total clock mismatch.
  const absl::Duration expected_cycle_correction =
      -kClockRateMismatch * kNumCycles * cycle_duration_;
  const absl::Duration cycle_correction = synchronizer_->CycleCorrection();
  EXPECT_LT(cycle_correction, absl::ZeroDuration());
  EXPECT_LT(absl::AbsDuration(cycle_correction - expected_cycle_correction),
            kRelativeCorrectionTolerance *
                absl::AbsDuration(expected_cycle_correction))
      << "Cycle correction: " << cycle_correction
      << " Expected: " << expected_cycle_correction;

  // Reset before the lambdas' captured variables go out of scope.
  synchronizer_.reset();
}

TEST_F(ControlLoopSynchronizerTest, ReportsFaultToReadFunction) {
  std::atomic<bool> fail_send = false;
  std::atomic<bool> fault_received = false;

  const auto read_func = [this, &fault_received](
                             intrinsic::icon::RealtimeStatus fault,
                             std::optional<absl::Time>& read_time)
      -> intrinsic::icon::RealtimeStatus {
    com_clock_->SleepFor(cycle_duration_);
    if (!fault.ok()) {
      fault_received = true;
    }
    read_time = fake_clock_registry_.Now();
    ++read_count_;
    return intrinsic::icon::OkStatus();
  };

  intrinsic::ThreadOptions thread_options;
  const auto tick_func =
      [this, &fail_send](absl::Time) -> intrinsic::icon::RealtimeStatus {
    control_clock_->SleepFor(kTickDuration);
    ++tick_count_;
    if (fail_send) {
      return intrinsic::icon::InternalError("Failed to send");
    }
    return intrinsic::icon::OkStatus();
  };

  synchronizer_ = std::make_unique<ControlLoopSynchronizer>(
      read_func, tick_func,
      /*now=*/[this]() -> absl::Time { return fake_clock_registry_.Now(); },
      /*sleep_for=*/[this](absl::Duration d) { control_clock_->SleepFor(d); },
      thread_options, cycle_duration_, desired_phase_shift_);

  ASSERT_OK(synchronizer_->LaunchThreads());
  ASSERT_OK(synchronizer_->Start());

  // Run successfully for a bit
  test_observer_->SleepFor(cycle_duration_ * 10);
  EXPECT_FALSE(fault_received);

  // Inject send failure
  fail_send = true;
  test_observer_->SleepFor(cycle_duration_ * 10);
  EXPECT_TRUE(fault_received);
  // Reset before the lambdas captured variables go out of scope
  synchronizer_.reset();
}

struct TestParams {
  absl::Duration jitter_std_dev;
  absl::Duration max_jitter;
  absl::Duration clock_drift_per_cycle;
  absl::Duration cycle_duration;
  absl::Duration desired_phase_shift;
};

class ParametrizedControlLoopSynchronizerTest
    : public ::testing::TestWithParam<TestParams> {
 public:
  ParametrizedControlLoopSynchronizerTest() : params_(GetParam()) {}

  void SetUp() override {
    // Initialize the random number generator for jitter.
    std::random_device rd;
    rng_ = std::make_unique<std::mt19937>(rd());
    jitter_dist_ = std::make_unique<std::normal_distribution<double>>(
        0.0, absl::ToDoubleNanoseconds(params_.jitter_std_dev));
  }

  FakeLockstepClockRegistry fake_clock_registry_;
  std::atomic<bool> activated_;
  TestParams params_;
  std::unique_ptr<std::mt19937> rng_;
  std::unique_ptr<std::normal_distribution<double>> jitter_dist_;
};

TEST_P(ParametrizedControlLoopSynchronizerTest, HandlesJitterInReadFunction) {
  intrinsic::ThreadOptions thread_options;
  std::atomic<bool> motion_enabled = false;

  ASSERT_OK_AND_ASSIGN(auto com_clock,
                       fake_clock_registry_.Register("com_thread"));
  ASSERT_OK_AND_ASSIGN(auto control_clock,
                       fake_clock_registry_.Register("control_thread"));
  ASSERT_OK_AND_ASSIGN(auto test_observer,
                       fake_clock_registry_.Register("test_observer"));

  size_t num_status_packets_sent = 0;
  size_t num_status_packets_sent_when_enabled = 0;
  size_t num_command_packets_sent = 0;
  const absl::Time robot_start_time = fake_clock_registry_.Now();
  int cycle_count = 0;
  // A mock read function that introduces jitter.
  const auto readMotionStatusWithJitter =
      [this, &cycle_count, robot_start_time, &com_clock,
       &num_status_packets_sent, &motion_enabled,
       &num_status_packets_sent_when_enabled](
          intrinsic::icon::RealtimeStatus, std::optional<absl::Time>& read_time)
      -> intrinsic::icon::RealtimeStatus {
    // Simulate processing time and jitter
    double jitter_ns = (*jitter_dist_)(*rng_.get());
    // Cap jitter to the specified range if needed, but normal distribution
    // typically handles this by having values mostly within a few std devs.
    jitter_ns =
        std::clamp(jitter_ns, -absl::ToDoubleNanoseconds(params_.max_jitter),
                   absl::ToDoubleNanoseconds(params_.max_jitter));
    ++cycle_count;

    // Target arrival time based on start_time to prevent accumulation
    const absl::Time next_arrival =
        robot_start_time +
        cycle_count * (params_.cycle_duration + params_.clock_drift_per_cycle) +
        absl::Nanoseconds(jitter_ns);

    const absl::Duration sleep_dur = next_arrival - fake_clock_registry_.Now();
    // Advance fake clock for the processing delay
    com_clock.SleepFor(sleep_dur);
    read_time = fake_clock_registry_.Now();
    ++num_status_packets_sent;
    if (motion_enabled) {
      ++num_status_packets_sent_when_enabled;
    }
    return intrinsic::icon::OkStatus();
  };

  // Create the ControlLoopSynchronizer with fake dependencies
  ControlLoopSynchronizer synchronizer(
      readMotionStatusWithJitter,
      /*tick_clock=*/
      [&control_clock, &motion_enabled, &num_command_packets_sent](
          absl::Time) -> intrinsic::icon::RealtimeStatus {
        // ICON needs around 250 us per cycle
        control_clock.SleepFor(kTickDuration);
        if (motion_enabled) {
          ++num_command_packets_sent;
        }
        return intrinsic::icon::OkStatus();
      },
      /*now=*/[this]() -> absl::Time { return fake_clock_registry_.Now(); },
      /*sleep_for=*/
      [&control_clock](absl::Duration d) { control_clock.SleepFor(d); },
      thread_options, params_.cycle_duration, params_.desired_phase_shift);

  // Launch the threads. This assumes threads start in a paused/waiting state.
  ASSERT_OK(synchronizer.LaunchThreads());

  const auto start_time = absl::Now();
  ASSERT_OK(synchronizer.Start());
  test_observer.SleepFor(absl::Seconds(1));
  LOG(INFO) << "Enabling";
  motion_enabled = true;

  test_observer.SleepFor(absl::Seconds(10));
  const auto precision = absl::Microseconds(100);
  EXPECT_TRUE(synchronizer.IsPhaseAligned(precision))
      << "Current phase: " << synchronizer.CurrentPhaseShift()
      << " Desired: " << params_.desired_phase_shift
      << " Precision: " << precision;

  const size_t num_cycles =
      1.0 / absl::ToDoubleSeconds(params_.cycle_duration) * 60 * 60 * 5;
  LOG(INFO) << "Sleeping for " << num_cycles
            << " cycles. That is a duration of "
            << num_cycles * params_.cycle_duration;

  test_observer.SleepFor(num_cycles * params_.cycle_duration, absl::Minutes(3));
  motion_enabled = false;
  test_observer.SleepFor(params_.cycle_duration);

  LOG(INFO) << "Time passed: " << fake_clock_registry_.PassedTime()
            << " Roughly "
            << fake_clock_registry_.PassedTime() / params_.cycle_duration
            << " cycles";
  LOG(INFO) << "Realtime factor: "
            << fake_clock_registry_.PassedTime() / (absl::Now() - start_time);

  EXPECT_LE(absl::AbsDuration(synchronizer.CurrentPhaseShift() -
                              params_.desired_phase_shift),
            absl::Microseconds(40))
      << "Current phase shift: " << synchronizer.CurrentPhaseShift();
  EXPECT_LE(absl::AbsDuration(synchronizer.ClockDifferencePerCycle() -
                              params_.clock_drift_per_cycle),
            absl::Nanoseconds(2));
  EXPECT_LE(absl::AbsDuration(synchronizer.CorrectionPerCycle() -
                              params_.clock_drift_per_cycle),
            absl::Nanoseconds(2))
      << "CorrectionPerCycle: " << synchronizer.CorrectionPerCycle();

  EXPECT_NEAR(num_status_packets_sent_when_enabled, num_command_packets_sent,
              1);
  ASSERT_OK(fake_clock_registry_.Unregister("test_observer"));
  ASSERT_OK(fake_clock_registry_.Unregister("control_thread"));
  ASSERT_OK(fake_clock_registry_.Unregister("com_thread"));
  synchronizer.StopAndReset();
}

INSTANTIATE_TEST_SUITE_P(
    All, ParametrizedControlLoopSynchronizerTest,
    ::testing::Values(
        // r30ib+ 250Hz
        TestParams{
            .jitter_std_dev = absl::Microseconds(150),
            .max_jitter = absl::Milliseconds(1.5),
            .clock_drift_per_cycle = absl::Nanoseconds(20),
            .cycle_duration = absl::Milliseconds(4),
            .desired_phase_shift = absl::Milliseconds(1.5),
        },
        // r30ib+ 125Hz
        TestParams{
            .jitter_std_dev = absl::Microseconds(150),
            .max_jitter = absl::Milliseconds(1.5),
            .clock_drift_per_cycle = absl::Nanoseconds(50),
            .cycle_duration = absl::Milliseconds(8),
            .desired_phase_shift = absl::Milliseconds(1.5),
        },
        // r50ia 500Hz
        TestParams{
            .jitter_std_dev = absl::Microseconds(50),
            .max_jitter = absl::Milliseconds(0.25),
            .clock_drift_per_cycle = absl::Nanoseconds(5),
            .cycle_duration = absl::Milliseconds(2),
            .desired_phase_shift = absl::Milliseconds(1.5),
        },
        // Negative desired timeshift
        TestParams{
            .jitter_std_dev = absl::Microseconds(100),
            .max_jitter = absl::Milliseconds(1.0),
            .clock_drift_per_cycle = absl::Nanoseconds(10),
            .cycle_duration = absl::Milliseconds(5),
            .desired_phase_shift = absl::Milliseconds(-0.5),
        }),
    [](const ::testing::TestParamInfo<TestParams>& info) {
      std::string name = absl::StrCat(
          "JitterStdDev", absl::FormatDuration(info.param.jitter_std_dev),
          "_MaxJitter", absl::FormatDuration(info.param.max_jitter),
          "_ClockDrift", absl::FormatDuration(info.param.clock_drift_per_cycle),
          "_CycleDuration", absl::FormatDuration(info.param.cycle_duration),
          "_DesiredPhaseShift",
          absl::FormatDuration(info.param.desired_phase_shift));
      // Replace non-alphanumeric characters with underscores.
      std::replace_if(
          name.begin(), name.end(), [](char c) { return !std::isalnum(c); },
          '_');
      // Remove trailing underscores that might result from unit conversions.
      while (!name.empty() && name.back() == '_') {
        name.pop_back();
      }
      return name;
    });

}  // namespace
}  // namespace fanuc
