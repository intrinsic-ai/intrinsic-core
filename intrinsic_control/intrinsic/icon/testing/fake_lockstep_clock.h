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

#ifndef INTRINSIC_ICON_TESTING_FAKE_LOCKSTEP_CLOCK_H_
#define INTRINSIC_ICON_TESTING_FAKE_LOCKSTEP_CLOCK_H_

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
#include <thread>  // For std::this_thread::yield()
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc {

// FakeLockstepClockRegistry coordinates time advancement across multiple
// threads.
//
// Concept:
// This class implements a distributed clock synchronization mechanism for
// deterministic testing of multi-threaded components. Unlike a simple mock
// clock that advances globally when set, this registry ensures that all
// registered "participants" (threads owning a FakeClock) advance their
// local time in lockstep.
//
// How it works:
// 1. Registration: Threads obtain a FakeClock instance via Register().
//    Each FakeClock is assigned a unique ID.
// 2. Time Advancement: When a thread calls FakeClock::SleepFor(d), it
//    signifies that it has completed work up to time T + d.
// 3. Synchronization (The Barrier): The SleepFor call blocks the calling
//    thread until *all other* participants have also reached at least time
//    T + d. This acts as a synchronization barrier, preventing any single
//    thread from running too far ahead of others.
// 4. Global Time: The global "Now" is defined as the minimum time across
//    all participants. It effectively represents the safe, committed time
//    of the system.
//
// Use Case:
// This is particularly useful for testing control loops or distributed
// actors where race conditions on the system clock would otherwise lead to
// flaky tests. By controlling the relative speed of all threads, we can
// deterministically interleave execution.
// Depending on the setup etc a realtime factor of ~2k was achieved making it
// possible to run tests that would take very long in using the real clock in
// a very short time.
// For better performance this class uses busy waiting instead of mutexes and
// condition variables (~10x faster). Only long virtual sleeps actually use
// short real sleeps to save some CPU resources.
class FakeLockstepClockRegistry {
 public:
  // A thread-local view of the FakeLockstepClockRegistry. Do not use an
  // instance from multiple threads! Each thread/component should have its own
  // FakeClock instance.
  class FakeClock {
    friend class FakeLockstepClockRegistry;

    FakeClock(FakeLockstepClockRegistry& registry, size_t id)
        : registry_(registry), id_(id) {}

   public:
    // Returns the global simulated time (minimum of all participants).
    absl::Time Now() const { return registry_.Now(); }

    // Returns the total elapsed simulated time.
    absl::Duration PassedTime() const { return registry_.PassedTime(); }

    // Advances the local time of this participant by `d` and waits for
    // other participants to catch up.
    //
    // This is the primary synchronization primitive. Calling this asserts
    // that the thread has finished its work for the duration `d`.
    void SleepFor(absl::Duration d,
                  std::optional<absl::Duration> real_clock_timeout = {}) {
      registry_.SleepFor(id_, d, real_clock_timeout);
    }

   private:
    FakeLockstepClockRegistry& registry_;
    size_t id_;
  };

  explicit FakeLockstepClockRegistry(
      absl::Duration real_clock_timeout = absl::Seconds(10))
      : real_clock_timeout_(real_clock_timeout) {}

  // Returns the current global time, which is the minimum time reached by
  // all registered participants.
  absl::Time Now() const {
    return absl::UnixEpoch() +
           absl::Nanoseconds(latest_ns_.load(std::memory_order_acquire));
  }

  // Returns the total duration that has passed since the epoch (or start).
  // This corresponds to the global time advanced by the slowest participant.
  absl::Duration PassedTime() const {
    return absl::Nanoseconds(latest_ns_.load(std::memory_order_acquire));
  }

  // Advances the time for the participant identified by `id` by duration `d`.
  //
  // This method blocks until all other registered participants have advanced
  // their time to at least the new time of this participant. This ensures
  // lockstep execution.
  //
  // Args:
  //   id: The internal ID of the participant (managed by FakeClock).
  //   d: The duration to sleep/advance time.
  //   real_clock_timeout: An optional timeout on the *real-world* wall clock.
  //                       If the synchronization takes longer than this, the
  //                       function will log an error and return, preventing
  //                       test deadlocks.
  void SleepFor(size_t id, absl::Duration d,
                std::optional<absl::Duration> real_clock_timeout = {});

  // Registers a new participant with the given name.
  // Returns a FakeClock instance bound to this registry and the new ID.
  //
  // This should typically be called before starting the threads that will
  // use the returned FakeClock.
  absl::StatusOr<FakeClock> Register(absl::string_view name);

  absl::Status Unregister(absl::string_view name);

  // Returns a registered FakeClock by name.
  absl::StatusOr<FakeClock> Get(absl::string_view name);

 private:
  int64_t GetMinTimeAcrossAll() const;

  std::string FindNameForId(size_t id) const;

  struct ParticipantData {
    std::atomic<int64_t> time_passed{0};
    std::atomic<bool> removed{false};
  };
  // Stores each participant's current simulated time in nanoseconds.
  // The index is the participant ID.
  std::vector<std::unique_ptr<ParticipantData>> participant_times_ns_;
  // Maps participant name to its ID (index in participant_times_ns_).
  // This map is assumed to be accessed only during setup/teardown.
  std::map<std::string, size_t> name_to_id_;
  // The global latest simulated time that all participants have reached.
  std::atomic<int64_t> latest_ns_{0};
  // Timeout for the sleep to timeout on the real clock to not have an infinite
  // wait time when there is a bug.
  absl::Duration real_clock_timeout_;
  // The time when SleepFor() was called first.
  std::atomic<int64_t> first_sleep_real_clock_{0};
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FAKE_CLOCK_H_
