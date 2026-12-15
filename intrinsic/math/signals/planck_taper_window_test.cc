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

#include "intrinsic/math/signals/planck_taper_window.h"

#include <gtest/gtest.h>

#include <cstddef>

namespace intrinsic {
namespace {

const double kEps = 0.4;
const double kWidth = 10.0;
const double kSmallTolerance = 1e-12;

TEST(PlanckTaperWindowTest, EvaluatesCorrectlyForKnownValues) {
  // Is zero at beginning.
  EXPECT_NEAR(EvaluatePlanckTaperWindow(0.0, kEps, kWidth), 0.0,
              kSmallTolerance);

  // Is exactly one in the middle.
  EXPECT_NEAR(EvaluatePlanckTaperWindow(kWidth / 2.0, kEps, kWidth), 1.0,
              kSmallTolerance);

  // Is zero at the end.
  EXPECT_NEAR(EvaluatePlanckTaperWindow(kWidth, kEps, kWidth), 0.0,
              kSmallTolerance);

  // Is zero outside the window.
  EXPECT_NEAR(EvaluatePlanckTaperWindow(-1.0, kEps, kWidth), 0.0,
              kSmallTolerance);
  EXPECT_NEAR(EvaluatePlanckTaperWindow(kWidth + 1.0, kEps, kWidth), 0.0,
              kSmallTolerance);
}

TEST(PlanckTaperWindowTest, WindowIsSmooth) {
  size_t nTestPoints = 1000;

  double prev_value = EvaluatePlanckTaperWindow(-0.001, kEps, kWidth);

  for (size_t i = 0; i < nTestPoints; i++) {
    // The window function should change smoothly, difference between
    // neighbouring points is small.
    double value = EvaluatePlanckTaperWindow(
        kWidth / static_cast<double>(nTestPoints), kEps, kWidth);
    EXPECT_NEAR(prev_value, value, kSmallTolerance);
    prev_value = value;
  }
}

}  // namespace
}  // namespace intrinsic
