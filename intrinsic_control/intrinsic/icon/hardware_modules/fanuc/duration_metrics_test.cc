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

#include "intrinsic/icon/hardware_modules/fanuc/duration_metrics.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>

#include "absl/time/time.h"

namespace fanuc {
namespace {

TEST(DurationMetricsTest, InitialState) {
  DurationMetrics metrics;
  EXPECT_EQ(metrics.GetCount(), 0);
  EXPECT_EQ(metrics.GetMin(), std::nullopt);
  EXPECT_EQ(metrics.GetMax(), std::nullopt);
  EXPECT_EQ(metrics.GetAverage(), std::nullopt);
  EXPECT_EQ(metrics.GetStdDeviation(), std::nullopt);
}

TEST(DurationMetricsTest, SingleUpdate) {
  DurationMetrics metrics;
  const absl::Duration val = absl::Milliseconds(10);
  metrics.Update(val);

  EXPECT_EQ(metrics.GetCount(), 1);
  EXPECT_EQ(metrics.GetMin(), val);
  EXPECT_EQ(metrics.GetMax(), val);
  EXPECT_EQ(metrics.GetAverage(), val);
  EXPECT_EQ(metrics.GetStdDeviation(), std::nullopt);
}

TEST(DurationMetricsTest, MultipleUpdates) {
  DurationMetrics metrics;
  metrics.Update(absl::Milliseconds(10));
  metrics.Update(absl::Milliseconds(20));
  metrics.Update(absl::Milliseconds(30));

  EXPECT_EQ(metrics.GetCount(), 3);
  EXPECT_EQ(metrics.GetMin(), absl::Milliseconds(10));
  EXPECT_EQ(metrics.GetMax(), absl::Milliseconds(30));
  EXPECT_EQ(metrics.GetAverage(), absl::Milliseconds(20));
  // Std dev of {10, 20, 30} is 10.
  EXPECT_EQ(metrics.GetStdDeviation(), absl::Milliseconds(10));
}

TEST(DurationMetricsTest, Reset) {
  DurationMetrics metrics;
  metrics.Update(absl::Milliseconds(10));
  metrics.Reset();

  EXPECT_EQ(metrics.GetCount(), 0);
  EXPECT_EQ(metrics.GetMin(), std::nullopt);
  EXPECT_EQ(metrics.GetMax(), std::nullopt);
  EXPECT_EQ(metrics.GetAverage(), std::nullopt);
  EXPECT_EQ(metrics.GetStdDeviation(), std::nullopt);
}

TEST(DurationMetricsTest, NegativeDurations) {
  DurationMetrics metrics;
  metrics.Update(absl::Milliseconds(-10));
  metrics.Update(absl::Milliseconds(10));

  EXPECT_EQ(metrics.GetCount(), 2);
  EXPECT_EQ(metrics.GetMin(), absl::Milliseconds(-10));
  EXPECT_EQ(metrics.GetMax(), absl::Milliseconds(10));
  EXPECT_EQ(metrics.GetAverage(), absl::ZeroDuration());
  // Mean = 0.
  // Variances: (-10-0)^2 + (10-0)^2 = 100 + 100 = 200 ms^2.
  // Sample variance = 200 / (2-1) = 200 ms^2.
  // Std dev = sqrt(200) ms = 14.142 ms.
  EXPECT_NEAR(absl::ToDoubleMilliseconds(*metrics.GetStdDeviation()),
              std::sqrt(200.0), 1e-6);
}

}  // namespace
}  // namespace fanuc
