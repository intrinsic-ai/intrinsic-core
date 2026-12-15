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

#include "intrinsic/math/signals/numerical_differentiation.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/types/span.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/testing/malloc_test.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/math/ipow.h"

namespace intrinsic {
namespace {

using ::absl_testing::StatusIs;
using eigenmath::testing::IsApprox;
using icon::RealtimeIsOk;
using icon::RealtimeStatusIs;
using ::testing::HasSubstr;

constexpr double kDeltaT = 0.01;
constexpr double kNumSamples = 1000;

// During initial steps, we expected small deviations due to convergence.
std::array<double, TimeSeriesNumDiff<double>::kMaxOrder>
    expected_accuracy_during_convergence{{1e-1, 1e-1, 1e-1, 1e-1, 1e-1, 1e-1}};

// After convergence, the accuracy of the finite-differencing scheme is bounded
// by the discretization time to the power of the order. For very high orders we
// apply a default threshold to avoid numeric problems.
std::array<double, TimeSeriesNumDiff<double>::kMaxOrder>
    expected_accuracy_after_convergence{
        {kDeltaT, ::intrinsic::IPow(kDeltaT, 2), ::intrinsic::IPow(kDeltaT, 3),
         ::intrinsic::IPow(kDeltaT, 4), 1e-8, 1e-8}};

TEST(TimeSeriesNumDiffTest, WrongOrderCausesInvalidArgumentError) {
  TimeSeriesNumDiff<double> num_diff(kDeltaT);
  EXPECT_THAT(num_diff.FirstDerivativeBackward(-1),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(num_diff.SecondDerivativeBackward(-1),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_THAT(num_diff.FirstDerivativeBackward(0),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(num_diff.SecondDerivativeBackward(0),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));

  EXPECT_THAT(num_diff.FirstDerivativeBackward(
                  TimeSeriesNumDiff<double>::kMaxOrder + 1),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
  EXPECT_THAT(num_diff.SecondDerivativeBackward(
                  TimeSeriesNumDiff<double>::kMaxOrder + 1),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(TimeSeriesNumDiffTest, FirstDerivativeDoubleTest) {
  TimeSeriesNumDiff<double> num_diff(kDeltaT);

  for (int i = 0; i < kNumSamples; i++) {
    num_diff.Append(sin(i * kDeltaT));

    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
          double first_derivative, num_diff.FirstDerivativeBackward(order));

      // Test accuracy during convergence.
      if (i > 0 && i <= numdiff_internal::FiniteDifferenceTable::
                            kNumCoeffsForwardBackward) {
        EXPECT_NEAR(first_derivative, std::cos(i * kDeltaT),
                    expected_accuracy_during_convergence[order - 1]);
      }
      // Test accuracy after convergence.
      if (i >
          numdiff_internal::FiniteDifferenceTable::kNumCoeffsForwardBackward) {
        EXPECT_NEAR(first_derivative, std::cos(i * kDeltaT),
                    expected_accuracy_after_convergence[order - 1]);
      }
    }
  }
}

TEST(TimeSeriesNumDiffTest, SecondDerivativeDoubleTest) {
  TimeSeriesNumDiff<double> num_diff(kDeltaT);

  for (size_t i = 0; i < kNumSamples; i++) {
    num_diff.Append(std::sin(i * kDeltaT));

    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
          double second_derivative, num_diff.SecondDerivativeBackward(order));

      // Test accuracy during convergence.
      if (i > 1 && i <= numdiff_internal::FiniteDifferenceTable::
                            kNumCoeffsForwardBackward) {
        ASSERT_NEAR(second_derivative, -std::sin(i * kDeltaT),
                    expected_accuracy_during_convergence[order - 1]);
      }
      // Test accuracy after convergence.
      if (i >
          numdiff_internal::FiniteDifferenceTable::kNumCoeffsForwardBackward) {
        ASSERT_NEAR(second_derivative, -std::sin(i * kDeltaT),
                    expected_accuracy_after_convergence[order - 1]);
      }
    }
  }
}

TEST(TimeSeriesNumDiffTest, ResetWorks) {
  TimeSeriesNumDiff<double> num_diff(kDeltaT);

  int stop_index = kNumSamples / 2;
  // Run for a number of samples, then Reset().
  for (int i = 0; i < stop_index; i++) {
    num_diff.Append(sin(i * kDeltaT));
  }
  num_diff.Reset();

  // First and second derivative should be zero after resuming appending.
  num_diff.Append(sin(stop_index * kDeltaT));
  for (int order = 1; order < TimeSeriesNumDiff<double>::kMaxOrder; ++order) {
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(double first_derivative,
                                      num_diff.FirstDerivativeBackward(order));
    EXPECT_NEAR(first_derivative, 0.0, 1e-12);
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(double second_derivative,
                                      num_diff.SecondDerivativeBackward(order));
    EXPECT_NEAR(second_derivative, 0.0, 1e-12);
  }

  // First derivative should be non-zero after resuming appending, but second
  // derivative should be zero.
  num_diff.Append(sin((stop_index + 1) * kDeltaT));
  for (int order = 1; order < TimeSeriesNumDiff<double>::kMaxOrder; ++order) {
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(double first_derivative,
                                      num_diff.FirstDerivativeBackward(order));
    EXPECT_NE(first_derivative, 0.0);
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(double second_derivative,
                                      num_diff.SecondDerivativeBackward(order));
    EXPECT_NEAR(second_derivative, 0.0, 1e-12);
  }

  // Resume, and make sure that the error converges back to within expected
  // bounds.
  for (int i = stop_index + 2; i < kNumSamples; i++) {
    num_diff.Append(sin(i * kDeltaT));
    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
          double first_derivative, num_diff.FirstDerivativeBackward(order));

      // Test accuracy during re-convergence.
      if (i > stop_index + 2 && i <= numdiff_internal::FiniteDifferenceTable::
                                             kNumCoeffsForwardBackward +
                                         stop_index + 2) {
        EXPECT_NEAR(first_derivative, std::cos(i * kDeltaT),
                    expected_accuracy_during_convergence[order - 1]);
      }
      // Test accuracy after re-convergence.
      if (i >
          numdiff_internal::FiniteDifferenceTable::kNumCoeffsForwardBackward +
              stop_index + 2) {
        EXPECT_NEAR(first_derivative, std::cos(i * kDeltaT),
                    expected_accuracy_after_convergence[order - 1]);
      }
    }
  }
}

TEST(TimeSeriesNumDiffTest, FirstDerivativeEigenTest) {
  TimeSeriesNumDiff<eigenmath::VectorNd> num_diff(kDeltaT);

  for (int i = 0; i < kNumSamples; i++) {
    // sine wave as input.
    num_diff.Append(eigenmath::VectorNd::Constant(3, std::sin(i * kDeltaT)));

    eigenmath::VectorNd expected =
        eigenmath::VectorNd::Constant(3, std::cos(i * kDeltaT));

    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
          eigenmath::VectorNd first_derivative,
          num_diff.FirstDerivativeBackward(order));

      // Test accuracy during convergence.
      if (i > 0 && i <= numdiff_internal::FiniteDifferenceTable::
                            kNumCoeffsForwardBackward) {
        EXPECT_THAT(first_derivative,
                    IsApprox(expected,
                             expected_accuracy_during_convergence[order - 1]));
      }
      // Test accuracy after convergence.
      if (i >
          numdiff_internal::FiniteDifferenceTable::kNumCoeffsForwardBackward) {
        EXPECT_THAT(
            first_derivative,
            IsApprox(expected, expected_accuracy_after_convergence[order - 1]));
      }
    }
  }
}

TEST(TimeSeriesNumDiffTest, SecondDerivativeEigenTest) {
  TimeSeriesNumDiff<eigenmath::VectorNd> num_diff(kDeltaT);

  for (int i = 0; i < kNumSamples; i++) {
    // sine wave as input.
    num_diff.Append(eigenmath::VectorNd::Constant(3, std::sin(i * kDeltaT)));

    eigenmath::VectorNd expected =
        eigenmath::VectorNd::Constant(3, -std::sin(i * kDeltaT));

    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
          eigenmath::VectorNd second_derivative,
          num_diff.SecondDerivativeBackward(order));

      // Test accuracy during convergence.
      if (i > 0 && i <= numdiff_internal::FiniteDifferenceTable::
                            kNumCoeffsForwardBackward) {
        EXPECT_THAT(second_derivative,
                    IsApprox(expected,
                             expected_accuracy_during_convergence[order - 1]));
      }
      // Test accuracy after convergence.
      if (i >
          numdiff_internal::FiniteDifferenceTable::kNumCoeffsForwardBackward) {
        ASSERT_THAT(
            second_derivative,
            IsApprox(expected, expected_accuracy_after_convergence[order - 1]));
      }
    }
  }
}

TEST(TimeSeriesNumDiffTest, DoesNotMalloc) {
  TimeSeriesNumDiff<eigenmath::VectorNd> num_diff(kDeltaT);

  for (int i = 0; i < kNumSamples; i++) {
    IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
    num_diff.Append(eigenmath::VectorNd::Constant(3, std::sin(i * kDeltaT)));
    IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();

    for (int order = 1; order <= TimeSeriesNumDiff<double>::kMaxOrder;
         ++order) {
      {
        IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
        auto first_derivative_or = num_diff.FirstDerivativeBackward(order);
        IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
        EXPECT_THAT(first_derivative_or, RealtimeIsOk());
      }
      {
        IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
        auto second_derivative_or = num_diff.SecondDerivativeBackward(order);
        IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
        EXPECT_THAT(second_derivative_or, RealtimeIsOk());
      }
    }
  }
}

TEST(CentralDifferencesTest, FailsForTooLittleData) {
  EXPECT_THAT(ComputeFirstDerivativesCentral(
                  absl::MakeConstSpan(std::vector<double>{}), kDeltaT,
                  /*accuracy_order*/ 2),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("data needs to contain at least 2 points")));
  EXPECT_THAT(ComputeSecondDerivativesCentral(
                  absl::MakeConstSpan(std::vector<double>{}), kDeltaT,
                  /*accuracy_order*/ 2),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("data needs to contain at least 3 points")));
}

TEST(CentralDifferencesTest, FailsForNegativeSamplingTime) {
  // Create sine wave as test data.
  std::vector<double> data;
  for (int i = 0; i < 10; i++) {
    data.push_back(std::sin(i * kDeltaT));
  }

  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data),
                                             /*sampling_time_sec*/ -0.1,
                                             /*accuracy_order*/ 2),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Expected sampling time > 0")));
  EXPECT_THAT(ComputeSecondDerivativesCentral(absl::MakeConstSpan(data),
                                              /*sampling_time_sec*/ -0.1,
                                              /*accuracy_order*/ 2),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Expected sampling time > 0")));
}

TEST(CentralDifferencesTest, FailsForInvalidOrders) {
  // Create sine wave as test data.
  std::vector<double> data;
  for (int i = 0; i < 10; i++) {
    data.push_back(std::sin(i * kDeltaT));
  }

  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                             /*accuracy_order*/ 0),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                             /*accuracy_order*/ 1),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                             /*accuracy_order*/ 3),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                             /*accuracy_order*/ 5),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(ComputeFirstDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                             /*accuracy_order*/ 7),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("'accuracy_order' order must")));

  EXPECT_THAT(
      ComputeSecondDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                      /*accuracy_order*/ 0),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(
      ComputeSecondDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                      /*accuracy_order*/ 1),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(
      ComputeSecondDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                      /*accuracy_order*/ 3),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(
      ComputeSecondDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                      /*accuracy_order*/ 5),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("'accuracy_order' order must")));
  EXPECT_THAT(
      ComputeSecondDerivativesCentral(absl::MakeConstSpan(data), kDeltaT,
                                      /*accuracy_order*/ 7),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("'accuracy_order' order must")));
}

TEST(CentralDifferencesTest, FirstDerivativeWorksForFewSamples) {
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    for (int num_samples = 2; num_samples < 20; num_samples++) {
      ASSERT_OK_AND_ASSIGN(
          std::vector<double> first_derivatives,
          ComputeFirstDerivativesCentral(
              absl::MakeConstSpan(std::vector<double>(num_samples, 1.0)),
              /*sampling_time_sec*/ 1.0, order));

      ASSERT_EQ(first_derivatives.size(), num_samples);

      // compare against analytical solution.
      EXPECT_NEAR(first_derivatives.front(), 0.0, 1e-6);
      EXPECT_NEAR(first_derivatives.back(), 0.0, 1e-6);
    }
  }
}

TEST(CentralDifferencesTest, FirstDerivativeDoubleTest) {
  // Create sine wave as test data.
  std::vector<double> data;
  for (int i = 0; i < 130; i++) {
    data.push_back(std::sin(i * kDeltaT));
  }

  // Compute central finite differences for different accuracy orders.
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    ASSERT_OK_AND_ASSIGN(std::vector<double> first_derivatives,
                         ComputeFirstDerivativesCentral(
                             absl::MakeConstSpan(data), kDeltaT, order));

    ASSERT_EQ(first_derivatives.size(), data.size());

    // compare against analytical solution.
    for (int i = 0; i < data.size(); i++) {
      ASSERT_NEAR(first_derivatives.at(i), std::cos(i * kDeltaT),
                  expected_accuracy_after_convergence[order - 1]);
    }
  }
}

TEST(CentralDifferencesTest, FirstDerivativeEigenTest) {
  std::vector<eigenmath::VectorNd> data;
  for (int i = 0; i < 130; i++) {
    data.push_back(eigenmath::VectorNd::Constant(3, std::sin(i * kDeltaT)));
  }

  // Compute central finite differences for different accuracy orders.
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    ASSERT_OK_AND_ASSIGN(std::vector<eigenmath::VectorNd> first_derivatives,
                         ComputeFirstDerivativesCentral(
                             absl::MakeConstSpan(data), kDeltaT, order));

    ASSERT_EQ(first_derivatives.size(), data.size());

    // compare against analytical solution.
    for (int i = 0; i < data.size(); i++) {
      eigenmath::VectorNd expected =
          eigenmath::VectorNd::Constant(3, std::cos(i * kDeltaT));
      EXPECT_THAT(
          first_derivatives.at(i),
          IsApprox(expected, expected_accuracy_after_convergence[order - 1]));
    }
  }
}

TEST(CentralDifferencesTest, SecondDerivativeWorksForFewSamples) {
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    for (int num_samples = 3; num_samples < 21; num_samples++) {
      ASSERT_OK_AND_ASSIGN(
          std::vector<double> first_derivatives,
          ComputeSecondDerivativesCentral(
              absl::MakeConstSpan(std::vector<double>(num_samples, 1.0)),
              /*sampling_time_sec*/ 1.0, order));

      ASSERT_EQ(first_derivatives.size(), num_samples);

      // compare against analytical solution.
      EXPECT_NEAR(first_derivatives.front(), 0.0, 1e-6);
      EXPECT_NEAR(first_derivatives.back(), 0.0, 1e-6);
    }
  }
}

TEST(CentralDifferencesTest, SecondDerivativeDoubleTest) {
  // Create sine wave as test data.
  std::vector<double> data;
  for (int i = 0; i < 130; i++) {
    data.push_back(std::sin(i * kDeltaT));
  }

  // Compute central finite differences for different accuracy orders.
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    ASSERT_OK_AND_ASSIGN(std::vector<double> second_derivatives,
                         ComputeSecondDerivativesCentral(
                             absl::MakeConstSpan(data), kDeltaT, order));

    ASSERT_EQ(second_derivatives.size(), data.size());

    // compare against analytical solution.
    for (int i = 0; i < data.size(); i++) {
      ASSERT_NEAR(second_derivatives.at(i), -std::sin(i * kDeltaT),
                  expected_accuracy_after_convergence[order - 1]);
    }
  }
}

TEST(CentralDifferencesTest, SecondDerivativeEigenTest) {
  std::vector<eigenmath::VectorNd> data;
  for (int i = 0; i < 130; i++) {
    data.push_back(eigenmath::VectorNd::Constant(3, std::sin(i * kDeltaT)));
  }

  // Compute central finite differences for different accuracy orders.
  for (int order = 2;
       order <= numdiff_internal::FiniteDifferenceTable::kMaxOrder;
       order = order + 2) {
    ASSERT_OK_AND_ASSIGN(std::vector<eigenmath::VectorNd> second_derivatives,
                         ComputeSecondDerivativesCentral(
                             absl::MakeConstSpan(data), kDeltaT, order));

    ASSERT_EQ(second_derivatives.size(), data.size());

    // compare against analytical solution.
    for (int i = 0; i < data.size(); i++) {
      eigenmath::VectorNd expected =
          eigenmath::VectorNd::Constant(3, -std::sin(i * kDeltaT));
      EXPECT_THAT(
          second_derivatives.at(i),
          IsApprox(expected, expected_accuracy_after_convergence[order - 1]));
    }
  }
}

}  // namespace
}  // namespace intrinsic
