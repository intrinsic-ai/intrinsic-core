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

#include "intrinsic/icon/utils/clock.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <ctime>
#include <memory>
#include <utility>

#include "absl/log/check.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/duration.h"
#include "intrinsic/icon/utils/log_internal.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/strerror.h"

namespace intrinsic {

static inline int64_t MonotonicNowNSec() {
  timespec ts;
  (void)clock_gettime(CLOCK_MONOTONIC, &ts);
  return ToInt64Nanoseconds(DurationFromTimespec(ts));
}

// ----------------------------------------------------------------------------

// A monotonic clock.
class MonotonicClock : public Clock::IClockDriver {
 public:
  MonotonicClock() = default;

  // Implement Clock::IClockDriver.
  Clock::time_point now() const override {
    return timeFromNSec(MonotonicNowNSec());
  }
};

// A monotonic clock with an offset.
class OffsetClock : public Clock::IClockDriver {
 public:
  OffsetClock(Duration offset) : offset_(offset) {}

  // Implement Clock::IClockDriver.
  Clock::time_point now() const override {
    return timeFromNSec(MonotonicNowNSec()) + offset_;
  }

 private:
  const Duration offset_;
};

// A monotonic clock that starts at zero.
class ZeroedClock : public OffsetClock {
 public:
  ZeroedClock() : OffsetClock(Nanoseconds(-MonotonicNowNSec())) {}
};

std::shared_ptr<Clock::IClockDriver>* Clock::clock_ = nullptr;
std::shared_ptr<Clock::IClockDriver>* Clock::default_clock_ = nullptr;

Clock::time_point Clock::Now() noexcept {
  Init();
  return (*clock_)->now();
}

void Clock::Init() INTRINSIC_SUPPRESS_REALTIME_CHECK {
  static bool once = InitInternalOnce();
  (void)once;  // Used only to enforce one-time initialization.
}

static void LoggerGetTimeFunction(int64_t* robot_timestamp_ns,
                                  int64_t* wall_timestamp_ns) {
  *robot_timestamp_ns = Clock::now_ns();
  struct timespec ts_wall;
  clock_gettime(CLOCK_REALTIME, &ts_wall);
  *wall_timestamp_ns =
      ts_wall.tv_nsec + static_cast<uint64_t>(ts_wall.tv_sec) * NSECS_PER_SEC;
}

bool Clock::InitInternalOnce() {
  CHECK_EQ(clock_, nullptr);  // only called once.
  default_clock_ = new std::shared_ptr<IClockDriver>;
  clock_ = new std::shared_ptr<IClockDriver>;
  *default_clock_ = std::make_shared<MonotonicClock>();
  *clock_ = *default_clock_;
  icon::GlobalLogContext::SetTimeFunction(&LoggerGetTimeFunction);
  return true;
}

void Clock::setClockImpl(std::shared_ptr<IClockDriver> clock) {
  Init();
  if (clock == nullptr) {
    *clock_ = *default_clock_;
  } else {
    *clock_ = std::move(clock);
  }
}

namespace {

// This ensures that Clock::Init() is called once at initialization time,
// pre-empting any raciness later on.
const auto kUnused = Clock::Now();

}  // namespace

namespace icon {
namespace {

RealtimeStatus::MessageType FormatClockNanosleepError(int err) {
  return RealtimeStatus::StrCat(
      "clock_nanosleep failed with error: ", StrError(err), " (", err, ")");
}

}  // namespace

Time FindNextCycleEnd(Time now, Time end, Duration period) {
  CHECK_GT(period.count(), 0) << "Period must be greater than 0.";

  // If we haven't reached the end, return the next end.
  if (now < end) return end + period;

  // Calculate how many cycles we missed.
  auto missed_cycles = (now - end) / period;
  return end + period * (missed_cycles + 1);
}

RealtimeStatus SleepUntil(Time deadline,
                          const std::atomic<bool>* stop_requested) {
  static_assert(std::atomic<bool>::is_always_lock_free,
                "stop_requested atomic must be lock-free for real-time use.");
  // Reject negative deadlines before `Clock::ToTimespec` because POSIX
  // `clock_nanosleep` requires `tv_sec >= 0` and `ToTimespec` negates negative
  // durations (which would overflow on `Clock::time_point::min()`).
  if (deadline < Clock::Zero()) {
    return InvalidArgumentError(RealtimeStatus::StrCat(
        "SleepUntil deadline must be >= 0 on CLOCK_MONOTONIC, got ",
        Clock::ToNSec(deadline), " ns"));
  }
  const std::timespec deadline_ts = Clock::ToTimespec(deadline);
  int ret = 0;
  do {
    if (stop_requested != nullptr &&
        stop_requested->load(std::memory_order_acquire)) {
      return CancelledError("SleepUntil cancelled by stop request.");
    }
    // Suppressed from the real-time static analyzer because blocking until the
    // deadline is the intended behavior for callers of `SleepUntil`.
    ret = [&deadline_ts]() INTRINSIC_SUPPRESS_REALTIME_CHECK {
      return clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline_ts,
                             nullptr);
    }();
  } while (ret == EINTR);

  switch (ret) {
    case 0:
      return OkStatus();
    case EINVAL:
      return InvalidArgumentError(FormatClockNanosleepError(ret));
    default:
      return InternalError(FormatClockNanosleepError(ret));
  }
}

}  // namespace icon
}  // namespace intrinsic
