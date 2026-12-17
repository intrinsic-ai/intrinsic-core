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


#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/testing/malloc_test.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"

namespace fanuc::stream_motion {
namespace {

using ::absl_testing::StatusIs;
using ::testing::DoubleEq;
using ::testing::DoubleNear;
using ::testing::Each;
using ::testing::Gt;
using ::testing::HasSubstr;
using ::testing::NotNull;
using ::testing::Pointwise;
using ::testing::TestWithParam;
using ::testing::ValuesIn;

// Error margins.
constexpr double kSmallError{1e-9};
constexpr double kBigError{1e-2};

// Convenience structure for holding the resulting limit tables.
struct LimitTables {
  std::array<intrinsic::JointLimits, kNumLimitValues> zero_payload_limits;
  std::array<intrinsic::JointLimits, kNumLimitValues> max_payload_limits;
};

double ScalingFactorForTcpSpeedRatio(const double tcp_speed_ratio) {
  return 1.0 / (0.95 * 0.95) * std::pow((tcp_speed_ratio - 1), 2) + 1;
}

double ScalingFactorForIndex(const size_t index) {
  return ScalingFactorForTcpSpeedRatio(static_cast<double>(index + 1) /
                                       kNumLimitValues);
}

intrinsic::JointLimits MaxPayloadLimits() {
  intrinsic::JointLimits max_payload_limits;
  CHECK_OK(max_payload_limits.SetSize(6));
  max_payload_limits.max_velocity << 1.0, 2.0, 3.0, 4.0, 5.0, 6.0;
  max_payload_limits.max_acceleration << 6.0, 5.0, 4.0, 3.0, 2.0, 1.0;
  max_payload_limits.max_jerk << 1.0, 3.0, 5.0, 7.0, 9.0, 11.0;
  return max_payload_limits;
}

intrinsic::JointLimits ExpectedMaxPayloadLimits() {
  intrinsic::JointLimits max_payload_limits;
  CHECK_OK(max_payload_limits.SetSize(6));
  max_payload_limits.max_velocity << 1.0, 1.0, 1.0, 4.0, 5.0, 6.0;
  max_payload_limits.max_acceleration << 6.0, 2.0, 2.0, 3.0, 2.0, 1.0;
  max_payload_limits.max_jerk << 1.0, 1.5, 1.5, 7.0, 9.0, 11.0;
  return max_payload_limits;
}

intrinsic::JointLimits ZeroPayloadLimits() {
  intrinsic::JointLimits zero_payload_limits;
  CHECK_OK(zero_payload_limits.SetSize(6));
  zero_payload_limits.max_velocity << 2.0, 3.0, 4.0, 5.0, 6.0, 7.0;
  zero_payload_limits.max_acceleration << 7.0, 6.0, 5.0, 4.0, 3.0, 2.0;
  zero_payload_limits.max_jerk << 2.0, 4.0, 6.0, 8.0, 10.0, 12.0;
  return zero_payload_limits;
}

intrinsic::JointLimits ExpectedZeroPayloadLimits() {
  intrinsic::JointLimits zero_payload_limits;
  CHECK_OK(zero_payload_limits.SetSize(6));
  zero_payload_limits.max_velocity << 2.0, 1.5, 1.5, 5.0, 6.0, 7.0;
  zero_payload_limits.max_acceleration << 7.0, 2.5, 2.5, 4.0, 3.0, 2.0;
  zero_payload_limits.max_jerk << 2.0, 2.0, 2.0, 8.0, 10.0, 12.0;
  return zero_payload_limits;
}

LimitTables FanucLimits() {
  const intrinsic::JointLimits max_payload_limits{MaxPayloadLimits()};
  const intrinsic::JointLimits zero_payload_limits{ZeroPayloadLimits()};

  LimitTables fanuc_limits;
  for (size_t i = 0; i < kNumLimitValues; ++i) {
    const double scaling_factor = ScalingFactorForIndex(i);
    fanuc_limits.zero_payload_limits[i] =
        ScaleLimits(zero_payload_limits, scaling_factor);
    fanuc_limits.max_payload_limits[i] =
        ScaleLimits(max_payload_limits, scaling_factor);
  }

  return fanuc_limits;
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsForMaxPayload) {
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, 1.0));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(
      system_limits.max_velocity,
      Pointwise(DoubleNear(kSmallError), {0.98, 0.98, 0.98, 3.92, 4.9, 5.88}));
  EXPECT_THAT(
      system_limits.max_acceleration,
      Pointwise(DoubleNear(kSmallError), {5.88, 1.96, 1.96, 2.94, 1.96, 0.98}));
  EXPECT_THAT(system_limits.max_jerk,
              Pointwise(DoubleNear(kSmallError),
                        {0.98, 1.47, 1.47, 6.86, 8.82, 10.78}));
  EXPECT_THAT(system_limits.max_position,
              Each(DoubleEq(std::numeric_limits<double>::infinity())));
  EXPECT_THAT(system_limits.min_position,
              Each(DoubleEq(-std::numeric_limits<double>::infinity())));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsForZeroPayload) {
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, 0.0));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(
      system_limits.max_velocity,
      Pointwise(DoubleNear(kSmallError), {1.96, 1.47, 1.47, 4.9, 5.88, 6.86}));
  EXPECT_THAT(
      system_limits.max_acceleration,
      Pointwise(DoubleNear(kSmallError), {6.86, 2.45, 2.45, 3.92, 2.94, 1.96}));
  EXPECT_THAT(
      system_limits.max_jerk,
      Pointwise(DoubleNear(kSmallError), {1.96, 1.96, 1.96, 7.84, 9.8, 11.76}));
  EXPECT_THAT(system_limits.max_position,
              Each(DoubleEq(std::numeric_limits<double>::infinity())));
  EXPECT_THAT(system_limits.min_position,
              Each(DoubleEq(-std::numeric_limits<double>::infinity())));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsForMiddlePayload) {
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, 0.5));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.max_velocity,
              Pointwise(DoubleNear(kSmallError),
                        {1.47, 1.225, 1.225, 4.41, 5.39, 6.37}));
  EXPECT_THAT(system_limits.max_acceleration,
              Pointwise(DoubleNear(kSmallError),
                        {6.37, 2.205, 2.205, 3.43, 2.45, 1.47}));
  EXPECT_THAT(system_limits.max_jerk,
              Pointwise(DoubleNear(kSmallError),
                        {1.47, 1.715, 1.715, 7.35, 9.31, 11.27}));
  EXPECT_THAT(system_limits.max_position,
              Each(DoubleEq(std::numeric_limits<double>::infinity())));
  EXPECT_THAT(system_limits.min_position,
              Each(DoubleEq(-std::numeric_limits<double>::infinity())));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnNegativePayload) {
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, -0.1)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.status(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Payload ratio must be between 0 and 1")));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnTooLargePayload) {
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, 1.1)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.status(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Payload ratio must be between 0 and 1")));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnEmptyLimitTables) {
  const LimitTables fanuc_limits{FanucLimits()};
  const std::array<intrinsic::JointLimits, 0> empty_limits{};

  {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        system_limits{
            SystemLimitsFromFanucLimits(empty_limits, empty_limits, 0.5, 0.5)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_THAT(system_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("must not be empty")));
  }
  {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        system_limits{SystemLimitsFromFanucLimits(
            empty_limits, fanuc_limits.max_payload_limits, 0.5, 0.5)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_THAT(system_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("must not be empty")));
  }
  {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        system_limits{SystemLimitsFromFanucLimits(
            fanuc_limits.zero_payload_limits, empty_limits, 0.5, 0.5)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_THAT(system_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("must not be empty")));
  }
}

class FewerThanThreeJointsTest : public TestWithParam<size_t> {};

TEST_P(FewerThanThreeJointsTest, FailsWithInvalidArgument) {
  const size_t num_joints{GetParam()};
  LimitTables fanuc_limits;
  for (size_t i = 0; i < kNumLimitValues; ++i) {
    ASSERT_OK(fanuc_limits.zero_payload_limits[i].SetSize(num_joints));
    fanuc_limits.zero_payload_limits[i].max_velocity.setConstant(1.0);
    fanuc_limits.zero_payload_limits[i].max_acceleration.setConstant(1.0);
    fanuc_limits.zero_payload_limits[i].max_jerk.setConstant(1.0);
    ASSERT_OK(fanuc_limits.max_payload_limits[i].SetSize(num_joints));
    fanuc_limits.max_payload_limits[i].max_velocity.setConstant(1.0);
    fanuc_limits.max_payload_limits[i].max_acceleration.setConstant(1.0);
    fanuc_limits.max_payload_limits[i].max_jerk.setConstant(1.0);
  }

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 0.5, 0.5)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.status(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Expected at least 3 joints")));
}

INSTANTIATE_TEST_SUITE_P(
    FewerThanThreeJointsTests, FewerThanThreeJointsTest,
    ValuesIn<size_t>({0, 1, 2}),
    [](const testing::TestParamInfo<FewerThanThreeJointsTest::ParamType>&
           info) { return std::to_string(info.param) + "_joints"; });

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnInconsistentJointCounts) {
  LimitTables fanuc_limits{FanucLimits()};
  ASSERT_OK(fanuc_limits.max_payload_limits.back().SetSize(4));

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 0.5, 0.5)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.status(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Inconsistent joint count")));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnInconsistentEntryVectorSizes) {
  LimitTables fanuc_limits{FanucLimits()};
  fanuc_limits.zero_payload_limits[0].max_velocity.resize(2);

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 0.5, 0.5)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(system_limits.status(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("inconsistent joint sizes")));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnTooFewTableRows) {
  const std::vector<intrinsic::JointLimits> zero_payload_limits{
      ZeroPayloadLimits()};
  const std::vector<intrinsic::JointLimits> max_payload_limits{
      MaxPayloadLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits> system_limits{
      SystemLimitsFromFanucLimits(zero_payload_limits, max_payload_limits, 0.5,
                                  0.5)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(
      system_limits.status(),
      StatusIs(absl::StatusCode::kInternal, HasSubstr("Too few limit values")));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnNonFiniteRatios) {
  const LimitTables fanuc_limits{FanucLimits()};
  const std::array<double, 3> non_finite_values{
      std::numeric_limits<double>::quiet_NaN(),
      std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity(),
  };

  for (const double value : non_finite_values) {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        bad_speed_limits{SystemLimitsFromFanucLimits(
            fanuc_limits.zero_payload_limits, fanuc_limits.max_payload_limits,
            value, 0.5)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_THAT(bad_speed_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("TCP speed ratio")));

    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        bad_payload_limits{SystemLimitsFromFanucLimits(
            fanuc_limits.zero_payload_limits, fanuc_limits.max_payload_limits,
            0.5, value)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_THAT(bad_payload_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("Payload ratio")));
  }
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnNonFiniteLimitValues) {
  constexpr std::array<double, 3> non_finite_values{
      std::numeric_limits<double>::quiet_NaN(),
      std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity(),
  };
  struct LimitFieldMutator {
    absl::string_view description;
    absl::AnyInvocable<void(LimitTables&, double) const> mutate;
  };
  const std::array<LimitFieldMutator, 3> mutators{{
      {.description = "zero_payload_limits[0].max_velocity(0)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.zero_payload_limits[0].max_velocity(0) = value;
           }},
      {.description = "max_payload_limits[0].max_acceleration(1)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.max_payload_limits[0].max_acceleration(1) = value;
           }},
      {.description = "max_payload_limits.back().max_jerk(2)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.max_payload_limits.back().max_jerk(2) = value;
           }},
  }};

  for (const double value : non_finite_values) {
    for (const auto& mutator : mutators) {
      ASSERT_THAT(mutator.mutate, NotNull())
          << "Mutator: " << mutator.description;
      LimitTables fanuc_limits{FanucLimits()};
      mutator.mutate(fanuc_limits, value);

      IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
      const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
          system_limits{SystemLimitsFromFanucLimits(
              fanuc_limits.zero_payload_limits, fanuc_limits.max_payload_limits,
              0.5, 0.5)};
      IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

      EXPECT_THAT(system_limits.status(),
                  StatusIs(absl::StatusCode::kInvalidArgument,
                           HasSubstr("non-finite values")))
          << "Mutator: " << mutator.description << ", value: " << value;
    }
  }
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsAllowsInfinitePositionAndTorqueLimits) {
  LimitTables fanuc_limits{FanucLimits()};
  for (size_t i = 0; i < kNumLimitValues; ++i) {
    fanuc_limits.zero_payload_limits[i].min_position.setConstant(
        -std::numeric_limits<double>::infinity());
    fanuc_limits.zero_payload_limits[i].max_position.setConstant(
        std::numeric_limits<double>::infinity());
    fanuc_limits.zero_payload_limits[i].max_torque.setConstant(
        std::numeric_limits<double>::infinity());
    fanuc_limits.max_payload_limits[i].min_position.setConstant(
        -std::numeric_limits<double>::infinity());
    fanuc_limits.max_payload_limits[i].max_position.setConstant(
        std::numeric_limits<double>::infinity());
    fanuc_limits.max_payload_limits[i].max_torque.setConstant(
        std::numeric_limits<double>::infinity());
  }

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits, 1.0, 0.5));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_TRUE(system_limits.max_velocity.allFinite());
  EXPECT_THAT(system_limits.max_velocity, Each(Gt(0.0)));
  EXPECT_TRUE(system_limits.max_acceleration.allFinite());
  EXPECT_THAT(system_limits.max_acceleration, Each(Gt(0.0)));
  EXPECT_TRUE(system_limits.max_jerk.allFinite());
  EXPECT_THAT(system_limits.max_jerk, Each(Gt(0.0)));
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsOnNonPositiveLimitValues) {
  constexpr std::array<double, 2> non_positive_values{0.0, -1.0};
  struct LimitFieldMutator {
    absl::string_view description;
    absl::AnyInvocable<void(LimitTables&, double) const> mutate;
  };
  const std::array<LimitFieldMutator, 3> mutators{{
      {.description = "zero_payload_limits[0].max_velocity(0)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.zero_payload_limits[0].max_velocity(0) = value;
           }},
      {.description = "max_payload_limits[0].max_acceleration(1)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.max_payload_limits[0].max_acceleration(1) = value;
           }},
      {.description = "max_payload_limits.back().max_jerk(2)",
       .mutate =
           [](LimitTables& limits, const double value) {
             limits.max_payload_limits.back().max_jerk(2) = value;
           }},
  }};

  for (const double value : non_positive_values) {
    for (const auto& mutator : mutators) {
      ASSERT_THAT(mutator.mutate, NotNull())
          << "Mutator: " << mutator.description;
      LimitTables fanuc_limits{FanucLimits()};
      mutator.mutate(fanuc_limits, value);

      IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
      const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
          system_limits{SystemLimitsFromFanucLimits(
              fanuc_limits.zero_payload_limits, fanuc_limits.max_payload_limits,
              0.5, 0.5)};
      IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

      EXPECT_THAT(system_limits.status(),
                  StatusIs(absl::StatusCode::kInvalidArgument,
                           HasSubstr("non-positive values")))
          << "Mutator: " << mutator.description << ", value: " << value;
    }
  }
}

TEST(SystemLimitsFromFanucLimitsTest,
     SystemLimitsFromFanucLimitsFailsWhenExtrapolationYieldsNonPositiveLimits) {
  // Steep drop between the 95% (index 18) and 100% (index 19) speed entries:
  // at tcp_speed_ratio = 1.05 (factor = 2.0), linear extrapolation hits 0.0;
  // above 1.05 (e.g., 1.25 or 1.5), linear extrapolation goes negative.
  LimitTables fanuc_limits;
  fanuc_limits.zero_payload_limits.fill(ScaleLimits(ZeroPayloadLimits(), 2.0));
  fanuc_limits.max_payload_limits.fill(ScaleLimits(MaxPayloadLimits(), 2.0));
  fanuc_limits.zero_payload_limits.back() = ZeroPayloadLimits();
  fanuc_limits.max_payload_limits.back() = MaxPayloadLimits();

  constexpr std::array<double, 2> valid_ratios{1.0, 1.02};
  for (const double valid_ratio : valid_ratios) {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
        const intrinsic::JointLimits system_limits,
        SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                    fanuc_limits.max_payload_limits,
                                    valid_ratio, 0.5));
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
    EXPECT_TRUE(system_limits.IsValid()) << "tcp_speed_ratio: " << valid_ratio;
  }

  constexpr std::array<double, 3> invalid_ratios{1.05, 1.25, 1.5};
  for (const double invalid_ratio : invalid_ratios) {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    const intrinsic::icon::RealtimeStatusOr<intrinsic::JointLimits>
        system_limits{SystemLimitsFromFanucLimits(
            fanuc_limits.zero_payload_limits, fanuc_limits.max_payload_limits,
            invalid_ratio, 0.5)};
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

    EXPECT_THAT(system_limits.status(),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         HasSubstr("not positive and finite")))
        << "tcp_speed_ratio: " << invalid_ratio;
  }
}

struct DifferentTcpSpeedsParams {
  std::string test_name;
  double tcp_speed_ratio;
  double expected_limits_factor;
};

using DifferentTcpSpeedsTest = TestWithParam<DifferentTcpSpeedsParams>;

TEST_P(DifferentTcpSpeedsTest, WithMaxPayload) {
  const DifferentTcpSpeedsParams& test_params{GetParam()};
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits,
                                  test_params.tcp_speed_ratio, 1.0));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  const intrinsic::JointLimits expected_limits{ScaleLimits(
      ExpectedMaxPayloadLimits(), test_params.expected_limits_factor)};

  // Compare the limits with kBigError because the expected values are exactly
  // calculated and the actual values are calculated based on the linear
  // interpolation.
  EXPECT_THAT(system_limits.max_velocity,
              Pointwise(DoubleNear(kBigError), expected_limits.max_velocity));
  EXPECT_THAT(
      system_limits.max_acceleration,
      Pointwise(DoubleNear(kBigError), expected_limits.max_acceleration));
  EXPECT_THAT(system_limits.max_jerk,
              Pointwise(DoubleNear(kBigError), expected_limits.max_jerk));
  EXPECT_THAT(system_limits.max_position,
              Each(DoubleEq(std::numeric_limits<double>::infinity())));
  EXPECT_THAT(system_limits.min_position,
              Each(DoubleEq(-std::numeric_limits<double>::infinity())));
}

TEST_P(DifferentTcpSpeedsTest, WithZeroPayload) {
  const DifferentTcpSpeedsParams& test_params{GetParam()};
  const LimitTables fanuc_limits{FanucLimits()};

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const intrinsic::JointLimits system_limits,
      SystemLimitsFromFanucLimits(fanuc_limits.zero_payload_limits,
                                  fanuc_limits.max_payload_limits,
                                  test_params.tcp_speed_ratio, 0.0));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  const intrinsic::JointLimits expected_limits{ScaleLimits(
      ExpectedZeroPayloadLimits(), test_params.expected_limits_factor)};

  // Compare the limits with kBigError because the expected values are exactly
  // calculated and the actual values are calculated based on the linear
  // interpolation.
  EXPECT_THAT(system_limits.max_velocity,
              Pointwise(DoubleNear(kBigError), expected_limits.max_velocity));
  EXPECT_THAT(
      system_limits.max_acceleration,
      Pointwise(DoubleNear(kBigError), expected_limits.max_acceleration));
  EXPECT_THAT(system_limits.max_jerk,
              Pointwise(DoubleNear(kBigError), expected_limits.max_jerk));
  EXPECT_THAT(system_limits.max_position,
              Each(DoubleEq(std::numeric_limits<double>::infinity())));
  EXPECT_THAT(system_limits.min_position,
              Each(DoubleEq(-std::numeric_limits<double>::infinity())));
}

INSTANTIATE_TEST_SUITE_P(
    DifferentTcpSpeedsTests, DifferentTcpSpeedsTest,
    ValuesIn<DifferentTcpSpeedsParams>({
        {
            .test_name = "maximum_limits_for_zero_tcp_speed",
            .tcp_speed_ratio = 0.0,
            .expected_limits_factor = 0.98 * 2.0,
        },
        {
            .test_name = "maximum_limits_for_4_percent_tcp_speed",
            .tcp_speed_ratio = 0.04,
            .expected_limits_factor = 0.98 * 2.0,
        },
        {
            .test_name = "maximum_limits_for_5_percent_speed",
            .tcp_speed_ratio = 0.05,
            .expected_limits_factor = 0.98 * 2.0,
        },
        {
            .test_name = "scaled_limits_for_99_percent_speed",
            .tcp_speed_ratio = 0.99,
            .expected_limits_factor = 0.98 *
                                      ScalingFactorForTcpSpeedRatio(0.99),
        },
        {
            .test_name = "unscaled_limits_for_100_percent_speed",
            .tcp_speed_ratio = 1.0,
            .expected_limits_factor = 0.98,
        },
        {
            .test_name = "lower_limits_for_105_percent_speed",
            .tcp_speed_ratio = 1.05,
            .expected_limits_factor =
                0.98 * (2.0 - ScalingFactorForTcpSpeedRatio(0.95)),
        },
        {
            .test_name = "scaled_limits_for_value_between_points",
            .tcp_speed_ratio = 0.3732,
            .expected_limits_factor = 0.98 *
                                      ScalingFactorForTcpSpeedRatio(0.3732),
        },
    }),
    [](const testing::TestParamInfo<DifferentTcpSpeedsTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(SystemLimitsFromFanucLimitsTest, ApplicationLimitsFromSystemLimits) {
  intrinsic::JointLimits system_limits;
  ASSERT_OK(system_limits.SetSize(6));
  system_limits.max_velocity.setConstant(1.0);
  system_limits.max_acceleration.setConstant(2.0);
  system_limits.max_jerk.setConstant(3.0);

  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  const intrinsic::JointLimits application_limits{
      ApplicationLimitsFromSystemLimits(system_limits)};
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

  EXPECT_THAT(application_limits.max_velocity, Each(DoubleEq(0.9499)));
  EXPECT_THAT(application_limits.max_acceleration, Each(DoubleEq(1.8998)));
  EXPECT_THAT(application_limits.max_jerk, Each(DoubleEq(2.8497)));
}

}  // namespace
}  // namespace fanuc::stream_motion
