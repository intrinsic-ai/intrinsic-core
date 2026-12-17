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

#include "intrinsic/icon/testing/fake_lockstep_clock.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"

namespace fanuc {

void FakeLockstepClockRegistry::SleepFor(
    size_t id, absl::Duration d,
    std::optional<absl::Duration> real_clock_timeout) {
  if (first_sleep_real_clock_ == 0) {
    first_sleep_real_clock_ = absl::ToUnixNanos(absl::Now());
  }
  double realtime_factor =
      PassedTime() /
      (absl::Now() - absl::FromUnixNanos(first_sleep_real_clock_));
  // In the beginning the realtime factor might be small. If we do not give it
  // a minimum value here, we might sleep unnecessarily later in this
  // function.
  realtime_factor = std::max(realtime_factor, 10.0);
  const auto estimated_real_wait_time = d / realtime_factor;

  const int64_t current_ns =
      participant_times_ns_[id]->time_passed.load(std::memory_order_acquire);
  const int64_t end_ns = current_ns + absl::ToInt64Nanoseconds(d);
  participant_times_ns_[id]->time_passed.store(end_ns,
                                               std::memory_order_release);

  const absl::Time deadline =
      absl::Now() + (real_clock_timeout.has_value() ? *real_clock_timeout
                                                    : real_clock_timeout_);

  // We do not use mutexes and conditions here, since it is a lot slower. The
  // scheduler is then scheduling the threads most of the time.
  // Busy looping is 10+ times faster.
  while (absl::Now() < deadline) {
    // Bail out, if this subscriber gets deleted.
    if (participant_times_ns_[id]->removed) {
      return;
    }
    const int64_t min_ns = GetMinTimeAcrossAll();
    if (min_ns >= end_ns) {
      // Success. Update latest_ if we are the one to have reached the new
      // minimum. Use compare-and-swap to avoid races.
      int64_t current_latest = latest_ns_.load();
      while (min_ns > current_latest) {
        if (participant_times_ns_[id]->removed) {
          return;
        }
        if (latest_ns_.compare_exchange_weak(current_latest, min_ns)) {
          break;
        }
        current_latest = latest_ns_.load();  // Reload if CAS failed
      }
      return;
    }
    if (estimated_real_wait_time > absl::Milliseconds(1)) {
      absl::SleepFor(absl::Milliseconds(1));
    } else if (estimated_real_wait_time > absl::Microseconds(10)) {
      // Busy-wait with a yield to prevent pegging the CPU at 100%.
      std::this_thread::yield();
    }
  }
  // Timeout occurred
  LOG(ERROR) << "Sleep for " << d << " timed out for participant "
             << FindNameForId(id);
}

absl::StatusOr<FakeLockstepClockRegistry::FakeClock>
FakeLockstepClockRegistry::Register(absl::string_view name) {
  // Registration is assumed to happen before threads start for simplicity,
  // so no lock-free registration is implemented here.
  // If dynamic registration is needed during runtime, it would require a
  // mutex or more complex lock-free data structures for
  // participant_times_ns_. For this test, it's fine.
  size_t id = participant_times_ns_.size();
  participant_times_ns_.emplace_back(std::make_unique<ParticipantData>());
  name_to_id_[std::string(name)] = id;
  // No need to update latest_ns_ here, it's updated during SleepFor
  return FakeClock(*this, id);
}

absl::Status FakeLockstepClockRegistry::Unregister(absl::string_view name) {
  // For simplicity, unregistration is not fully implemented in a way that
  // shrinks the vector or reuses IDs in a lock-free manner.
  // It's assumed to be called when threads are stopped.
  // In a real system, managing participant lifecycles lock-free is complex.
  // For this test, it's sufficient to simply "forget" about the participant.
  // If the unregistering participant was the minimum, this could
  // affect GetMinTimeAcrossAll. For the test, it's called at the end.
  auto it = name_to_id_.find(std::string(name));
  if (it == name_to_id_.end()) {
    return absl::FailedPreconditionError(
        absl::StrCat(name, " is not registered."));
  }
  participant_times_ns_[it->second]->removed = true;

  name_to_id_.erase(std::string(name));
  LOG(INFO) << "Unregistered " << name << " with ID " << it->second;
  return absl::OkStatus();
}

absl::StatusOr<FakeLockstepClockRegistry::FakeClock>
FakeLockstepClockRegistry::Get(absl::string_view name) {
  auto it = name_to_id_.find(std::string(name));
  if (it == name_to_id_.end()) {
    return absl::NotFoundError(
        absl::StrCat("FakeClock with name '", name, "' not found."));
  }
  // Create a new FakeClock instance. This is safe because FakeClock only
  // holds a reference to the registry and the ID.
  return FakeClock(*this, it->second);
}

int64_t FakeLockstepClockRegistry::GetMinTimeAcrossAll() const {
  int64_t min_val = INT64_MAX;
  for (const auto& data : participant_times_ns_) {
    if (data->removed) {
      continue;
    }
    int64_t current_val = data->time_passed.load(std::memory_order_acquire);
    if (current_val < min_val) {
      min_val = current_val;
    }
  }
  return min_val;
}

std::string FakeLockstepClockRegistry::FindNameForId(size_t id) const {
  for (const auto& pair : name_to_id_) {
    if (pair.second == id) {
      return pair.first;
    }
  }
  return absl::StrCat("<Id:", id, ">");
}

}  // namespace fanuc
