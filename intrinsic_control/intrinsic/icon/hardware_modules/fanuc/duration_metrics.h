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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_DURATION_METRICS_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_DURATION_METRICS_H_

#include <algorithm>
#include <cmath>
#include <optional>

#include "absl/time/time.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/fixed_str_cat.h"
#include "intrinsic/icon/utils/fixed_string.h"
#include "intrinsic/util/invalid_until_set.h"

namespace fanuc {

// Helper class to track duration-based metrics like min, max, average, standard
// deviation and count. Real-time safe. All functions have complexity O(1).
class DurationMetrics {
 public:
  constexpr DurationMetrics() { Reset(); }

  // Updates the metrics with a new duration value.
  constexpr void Update(absl::Duration value) INTRINSIC_CHECK_REALTIME_SAFE {
    min_ = std::min(min_.value_or(absl::InfiniteDuration()), value);
    max_ = std::max(max_.value_or(-absl::InfiniteDuration()), value);
    // Note: If count_ overflows (which would take millions of years at 1000Hz),
    // the mean calculation below will divide by zero and result in infinity.
    count_++;
    const auto diff_from_average_n_1 = value - mean_;
    mean_ += diff_from_average_n_1 / count_;
    // Welford algorithm for incremental standard deviation
    const auto diff_from_average = value - mean_;
    squared_sum_of_avg_diff_sec_ +=
        absl::ToDoubleSeconds(diff_from_average_n_1) *
        absl::ToDoubleSeconds(diff_from_average);
  }

  // Returns the average duration, or std::nullopt if no values have been added.
  constexpr std::optional<absl::Duration> GetAverage() const
      INTRINSIC_CHECK_REALTIME_SAFE {
    return count_ > 0 ? std::optional<absl::Duration>{mean_} : std::nullopt;
  }
  // Returns the standard deviation.
  constexpr std::optional<absl::Duration> GetStdDeviation() const
      INTRINSIC_CHECK_REALTIME_SAFE {
    if (count_ <= 1) {
      return std::nullopt;
    }
    return absl::Seconds(
        std::sqrt(squared_sum_of_avg_diff_sec_ / (count_ - 1)));
  }
  // Returns the minimum duration, or std::nullopt if no values have been added.
  constexpr std::optional<absl::Duration> GetMin() const
      INTRINSIC_CHECK_REALTIME_SAFE {
    return min_;
  }
  // Returns the maximum duration, or std::nullopt if no values have been added.
  constexpr std::optional<absl::Duration> GetMax() const
      INTRINSIC_CHECK_REALTIME_SAFE {
    return max_;
  }
  // Returns the total number of updates.
  constexpr size_t GetCount() const INTRINSIC_CHECK_REALTIME_SAFE {
    return count_;
  }

  // Resets all internal values to their initial values.
  constexpr void Reset() INTRINSIC_CHECK_REALTIME_SAFE {
    min_ = std::nullopt;
    max_ = std::nullopt;
    count_ = 0;
    mean_ = absl::ZeroDuration();
    squared_sum_of_avg_diff_sec_ = 0.0;
  }

  // Returns metrics as a string without allocating memory on the heap.
  intrinsic::icon::FixedString<256> ToFixedString()
      INTRINSIC_CHECK_REALTIME_SAFE {
    return intrinsic::icon::FixedStrCat<256>(
        "Avg: ",
        absl::ToDoubleMilliseconds(GetAverage().value_or(absl::ZeroDuration())),
        " ms, Min: ",
        absl::ToDoubleMilliseconds(GetMin().value_or(absl::ZeroDuration())),
        " ms, Max: ",
        absl::ToDoubleMilliseconds(GetMax().value_or(absl::ZeroDuration())),
        " ms, StdDev: ",
        absl::ToDoubleMilliseconds(
            GetStdDeviation().value_or(absl::ZeroDuration())),
        " ms");
  }

 private:
  intrinsic::InvalidUntilSet<absl::Duration> min_;
  intrinsic::InvalidUntilSet<absl::Duration> max_;
  size_t count_ = 0;
  absl::Duration mean_;
  double squared_sum_of_avg_diff_sec_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_DURATION_METRICS_H_
