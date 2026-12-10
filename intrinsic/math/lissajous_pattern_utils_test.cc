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

#include "intrinsic/math/lissajous_pattern_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/testing/malloc_test.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/math/signals/numerical_differentiation.h"

namespace intrinsic {
namespace lissajous_pattern_details {
namespace {

constexpr double kSmallTolerance = 1e-5;
constexpr double kDefaultMaxVelocity = 0.01;

using ::absl_testing::StatusIs;
using eigenmath::testing::IsApprox;
using ::testing::ElementsAreArray;
using ::testing::IsSupersetOf;
using ::testing::Not;
using ::testing::SizeIs;
using ::testing::TestWithParam;

struct ToFractionTestCase {
  double alpha;
  int min_denominator;
  int max_denominator;
  int expected_numerator;
  int expected_denominator;
};

using ToFractionTest = TestWithParam<ToFractionTestCase>;
TEST_P(ToFractionTest, Works) {
  const ToFractionTestCase& test_case = GetParam();

  auto result = ToFraction(test_case.alpha, test_case.min_denominator,
                           test_case.max_denominator);
  EXPECT_EQ(result.first, test_case.expected_numerator);
  EXPECT_EQ(result.second, test_case.expected_denominator);
}

INSTANTIATE_TEST_SUITE_P(ToFractionTests, ToFractionTest,
                         ::testing::ValuesIn<ToFractionTestCase>({
                             {/*alpha=*/0.25,
                              /*min_denominator=*/2,
                              /*max_denominator=*/4,
                              /*expected_numerator=*/1,
                              /*expected_denominator=*/4},
                             {/*alpha=*/0.26,
                              /*min_denominator=*/2,
                              /*max_denominator=*/4,
                              /*expected_numerator=*/1,
                              /*expected_denominator=*/4},
                             {/*alpha=*/0.33,
                              /*min_denominator=*/2,
                              /*max_denominator=*/4,
                              /*expected_numerator=*/1,
                              /*expected_denominator=*/3},
                             {/*alpha=*/1.33,
                              /*min_denominator=*/2,
                              /*max_denominator=*/4,
                              /*expected_numerator=*/4,
                              /*expected_denominator=*/3},
                             {/*alpha=*/4.011,
                              /*min_denominator=*/1,
                              /*max_denominator=*/1,
                              /*expected_numerator=*/4,
                              /*expected_denominator=*/1},
                             {/*alpha=*/2.0 / 7.0,
                              /*min_denominator=*/1,
                              /*max_denominator=*/8,
                              /*expected_numerator=*/2,
                              /*expected_denominator=*/7},
                             {/*alpha=*/9.0 / 8.01,
                              /*min_denominator=*/4,
                              /*max_denominator=*/9,
                              /*expected_numerator=*/9,
                              /*expected_denominator=*/8},
                             {/*alpha=*/1.0 / 8.01,
                              /*min_denominator=*/4,
                              /*max_denominator=*/9,
                              /*expected_numerator=*/1,
                              /*expected_denominator=*/8},
                         }));

TEST(WholeNumberCandidates, WorksForRatio4) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(4));
  EXPECT_THAT(vec, SizeIs(4));
  EXPECT_THAT(vec, ElementsAreArray({1. / 4., 3. / 4., 4. / 1., 4. / 3.}));
}

TEST(WholeNumberCandidates, WorksForRatio5) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(5));
  EXPECT_THAT(vec, SizeIs(10));
  EXPECT_THAT(
      vec, ElementsAreArray({/*For up to 4*/ 1. / 4., 3. / 4., 4. / 1., 4. / 3.,
                             /*For up to 5*/ 1. / 5., 2. / 5., 4. / 5., 5. / 1.,
                             5. / 2., 5. / 4.}));
}

TEST(WholeNumberCandidates, WorksForRatio6) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(6));
  EXPECT_THAT(vec, SizeIs(14));
  EXPECT_THAT(vec, IsSupersetOf(
                       /*For up to 6*/ {1. / 6., 5. / 6., 6. / 1., 6. / 5.}));
}

TEST(WholeNumberCandidates, WorksForRatio7) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(7));
  EXPECT_THAT(vec, SizeIs(22));
  EXPECT_THAT(vec, IsSupersetOf(/*For up to 7*/
                                {1. / 7., 2. / 7., 4. / 7., 6. / 7., 7. / 1.,
                                 7. / 2., 7. / 4., 7. / 6.}));
}

TEST(WholeNumberCandidates, WorksForRatio8) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(8));
  EXPECT_THAT(vec, SizeIs(30));
  EXPECT_THAT(
      vec, ::testing::IsSupersetOf(/*For up to 8*/
                                   {1. / 8., 3. / 8., 5. / 8., 7. / 8., 8. / 1.,
                                    8. / 3., 8. / 5., 8. / 7.}));
}

TEST(WholeNumberCandidates, WorksForRatio9) {
  ASSERT_OK_AND_ASSIGN(auto vec,
                       GetFlatListOfBestSimpleWholeNumberRatioCandidate(9));
  EXPECT_THAT(vec, SizeIs(38));
  EXPECT_THAT(vec,
              IsSupersetOf({/*For up to 4*/ 1. / 4., 3. / 4., 4. / 1., 4. / 3.,
                            /*For up to 5*/ 1. / 5., 2. / 5., 4. / 5., 5. / 1.,
                            5. / 2., 5. / 4.}));
  EXPECT_THAT(vec, IsSupersetOf(/*For up to 9*/
                                {1. / 9., 2. / 9., 4. / 9., 8. / 9., 9. / 1.,
                                 9. / 2., 9. / 4., 9. / 8.}));
}

TEST(OptimizeLissajousPatternByRatioTest, FailsForOutOfRangeInteger) {
  EXPECT_THAT(OptimizeLissajousPatternByRatio(
                  /*x_size=*/1, /*y_size=*/1, /*max_lissajous_integer=*/3,
                  kDefaultMaxVelocity),
              StatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(OptimizeLissajousPatternByRatio(
                  /*x_size=*/1, /*y_size=*/1, /*max_lissajous_integer=*/10,
                  kDefaultMaxVelocity),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(OptimizeLissajousPatternByRatioTest, FailsForInvalidMaxVelocity) {
  EXPECT_THAT(OptimizeLissajousPatternByRatio(
                  /*x_size=*/1, /*y_size=*/1, /*max_lissajous_integer=*/3,
                  /*max_translational_velocity_per_dimension=*/-1.),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(OptimizeLissajousPatternByRatioTest,
     DoublesExecutionTimeWithHalfVelocityLimit) {
  ASSERT_OK_AND_ASSIGN(
      auto pattern,
      OptimizeLissajousPatternByRatio(
          /*x_size=*/1, /*y_size=*/1, /*max_lissajous_integer=*/5,
          /*max_translational_velocity_per_dimension'clang=*/1.0));
  ASSERT_OK_AND_ASSIGN(
      auto pattern_slow,
      OptimizeLissajousPatternByRatio(
          /*x_size=*/1, /*y_size=*/1,
          /*max_lissajous_integer=*/5,
          /*max_translational_velocity_per_dimension'clang=*/0.5));
  EXPECT_NEAR(pattern_slow.period_seconds, 2. * pattern.period_seconds,
              kSmallTolerance);
}

// Special case in which the pattern dimension is zero in y-direction.
TEST(OptimizeLissajousPatternByRatioTest, WorksForYSizeZero) {
  ASSERT_OK_AND_ASSIGN(
      auto pattern,
      OptimizeLissajousPatternByRatio(
          /*x_size=*/1, /*y_size=*/0.0,
          /*max_lissajous_integer=*/5,
          /*max_translational_velocity_per_dimension'clang=*/1.0));

  EXPECT_NEAR(pattern.y_amplitude, 0., kSmallTolerance);
  EXPECT_NEAR(pattern.x_amplitude, .5, kSmallTolerance);
  EXPECT_NEAR(pattern.period_seconds, M_PI, kSmallTolerance);
  EXPECT_NEAR(pattern.x_frequency, 2., kSmallTolerance);
}

// Special case in which the pattern dimension is zero in y-direction.
TEST(OptimizeLissajousPatternByRatioTest, WorksForXSizeZero) {
  ASSERT_OK_AND_ASSIGN(
      auto pattern,
      OptimizeLissajousPatternByRatio(
          /*x_size=*/0., /*y_size=*/1.0,
          /*max_lissajous_integer=*/5,
          /*max_translational_velocity_per_dimension'clang=*/1.0));

  EXPECT_NEAR(pattern.y_amplitude, 0.5, kSmallTolerance);
  EXPECT_NEAR(pattern.x_amplitude, 0., kSmallTolerance);
  EXPECT_NEAR(pattern.period_seconds, M_PI, kSmallTolerance);
  EXPECT_NEAR(pattern.y_frequency, 2., kSmallTolerance);
}

// Special case in which the pattern dimension is zero in both x and
// y-direction.
TEST(OptimizeLissajousPatternByRatioTest, WorksForXandYSizeZero) {
  ASSERT_OK_AND_ASSIGN(
      auto pattern,
      OptimizeLissajousPatternByRatio(
          /*x_size=*/0.0, /*y_size=*/0.0,
          /*max_lissajous_integer=*/5,
          /*max_translational_velocity_per_dimension'clang=*/1.0));

  EXPECT_NEAR(pattern.y_amplitude, 0., kSmallTolerance);
  EXPECT_NEAR(pattern.x_amplitude, 0., kSmallTolerance);
  EXPECT_NEAR(pattern.period_seconds, 0., kSmallTolerance);

  // Velocity is zero for both dimensions, check for a few time points.
  for (double t = 0; t <= 0.1; t += 0.005) {
    EXPECT_THAT(EvaluateLissajousPatternVelocity(t, pattern),
                IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance));
  }
}

struct LissajousPatternTestCase {
  double x_size;
  double y_size;
  double max_velocity;
  double max_lissajous_integer = 5;
};

using GeometricPatternTest = TestWithParam<LissajousPatternTestCase>;
TEST_P(GeometricPatternTest, IsPeriodic) {
  const LissajousPatternTestCase& test_case = GetParam();

  ASSERT_OK_AND_ASSIGN(
      const GeometricalLissajousPattern pattern,
      OptimizeLissajousPatternByRatio(test_case.x_size, test_case.y_size,
                                      test_case.max_lissajous_integer,
                                      test_case.max_velocity));

  // Test periodicity of pattern.
  EXPECT_THAT(
      EvaluateLissajousPatternPosition(/*time_since_start_sec=*/0.0, pattern),
      IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance));
  EXPECT_THAT(EvaluateLissajousPatternPosition(
                  /*time_since_start_sec=*/pattern.period_seconds, pattern),
              IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance));
  EXPECT_THAT(EvaluateLissajousPatternPosition(
                  /*time_since_start_sec=*/2 * pattern.period_seconds, pattern),
              IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance));
  // Position should not be zero in between
  EXPECT_THAT(
      EvaluateLissajousPatternPosition(
          /*time_since_start_sec=*/1.4 * pattern.period_seconds, pattern),
      Not(IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance)));
  EXPECT_THAT(
      EvaluateLissajousPatternPosition(
          /*time_since_start_sec=*/0.6 * pattern.period_seconds, pattern),
      Not(IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance)));

  // Test velocity of pattern.
  EXPECT_THAT(
      EvaluateLissajousPatternVelocity(/*time_since_start_sec=*/0.0, pattern),
      Not(IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance)));
  EXPECT_THAT(EvaluateLissajousPatternVelocity(
                  /*time_since_start_sec=*/pattern.period_seconds, pattern),
              Not(IsApprox(eigenmath::Vector2d::Zero(), kSmallTolerance)));
}

TEST_P(GeometricPatternTest, IsDifferentiallyConsistentAndSticksToMaxVelocity) {
  const LissajousPatternTestCase& test_case = GetParam();

  ASSERT_OK_AND_ASSIGN(
      const GeometricalLissajousPattern pattern,
      OptimizeLissajousPatternByRatio(test_case.x_size, test_case.y_size,
                                      test_case.max_lissajous_integer,
                                      test_case.max_velocity));

  ASSERT_GT(pattern.period_seconds, 0.0);

  const double kDtSeconds = 0.001;
  TimeSeriesNumDiff<eigenmath::Vector2d> num_diff(kDtSeconds);
  for (double t = 0; t < pattern.period_seconds; t += kDtSeconds) {
    eigenmath::Vector2d position =
        EvaluateLissajousPatternPosition(/*time_since_start_sec=*/t, pattern);
    num_diff.Append(position);
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(eigenmath::Vector2d numdiff_velocity,
                                      num_diff.FirstDerivativeBackward(2));
    eigenmath::Vector2d velocity =
        EvaluateLissajousPatternVelocity(/*time_since_start_sec=*/t, pattern);
    // Skip first sample for consistency with num-diff.
    if (t >= kDtSeconds)
      EXPECT_THAT(velocity, IsApprox(numdiff_velocity, 1e-4));
  }
}

TEST_P(GeometricPatternTest, DoesNotMalloc) {
  const LissajousPatternTestCase& test_case = GetParam();

  ASSERT_OK_AND_ASSIGN(
      const GeometricalLissajousPattern pattern,
      OptimizeLissajousPatternByRatio(test_case.x_size, test_case.y_size,
                                      test_case.max_lissajous_integer,
                                      test_case.max_velocity));

  ASSERT_GT(pattern.period_seconds, 0.0);

  const double kDtSeconds = 0.01;
  for (double t = 0; t < pattern.period_seconds; t += kDtSeconds) {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    EvaluateLissajousPatternPosition(/*time_since_start_sec=*/t, pattern);
    EvaluateLissajousPatternVelocity(/*time_since_start_sec=*/t, pattern);
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
  }
}

INSTANTIATE_TEST_SUITE_P(GeometricPatternTests, GeometricPatternTest,
                         ::testing::ValuesIn<LissajousPatternTestCase>({
                             {
                                 .x_size = 1,
                                 .y_size = 1,
                                 .max_velocity = kDefaultMaxVelocity,
                             },
                             {
                                 .x_size = 1,
                                 .y_size = 1,
                                 .max_velocity = kDefaultMaxVelocity,
                             },
                             {
                                 .x_size = 1,
                                 .y_size = 1,
                                 .max_velocity = kDefaultMaxVelocity,
                                 .max_lissajous_integer = kMinLissajousRatio,
                             },
                             {
                                 .x_size = 10,
                                 .y_size = 0.5,
                                 .max_velocity = kDefaultMaxVelocity,
                                 .max_lissajous_integer = kMaxLissajousRatio,
                             },
                         }));

}  // namespace
}  // namespace lissajous_pattern_details
}  // namespace intrinsic
