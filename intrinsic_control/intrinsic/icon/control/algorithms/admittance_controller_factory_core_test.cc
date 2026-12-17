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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <memory>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/icon/actions/cartesian_impedance_parameters.h"
#include "intrinsic/icon/control/algorithms/admittance_controller_factory.h"
#include "intrinsic/icon/control/algorithms/admittance_controller_interface.h"
#include "intrinsic/icon/control/algorithms/cartesian_admittance_controller.h"

namespace intrinsic::icon {
namespace {

using ::absl_testing::StatusIs;

constexpr size_t kNumJoints = 6;
constexpr double kControlFrequencyHz = 1000.0;

TEST(AdmittanceControllerFactoryCoreTest,
     CreatesCartesianControllerWhenLimitsDisabled) {
  cartesian_impedance::Constraints constraints;
  constraints.enforce_cartesian_and_joint_limits = false;

  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdmittanceControllerInterface> controller,
      CreateAdmittanceController(kNumJoints, kControlFrequencyHz, constraints));
  EXPECT_NE(dynamic_cast<CartesianAdmittanceController*>(controller.get()),
            nullptr);
}

TEST(AdmittanceControllerFactoryCoreTest,
     CreatesCartesianControllerWhenLimitsEnabled) {
  cartesian_impedance::Constraints constraints;
  constraints.enforce_cartesian_and_joint_limits = true;

  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdmittanceControllerInterface> controller,
      CreateAdmittanceController(kNumJoints, kControlFrequencyHz, constraints));
  EXPECT_NE(dynamic_cast<CartesianAdmittanceController*>(controller.get()),
            nullptr);
}

TEST(AdmittanceControllerFactoryCoreTest, FailsWhenNumJointsIsZero) {
  cartesian_impedance::Constraints constraints;
  EXPECT_THAT(CreateAdmittanceController(/*num_joints=*/0, kControlFrequencyHz,
                                         constraints),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

TEST(AdmittanceControllerFactoryCoreTest, FailsWhenControlFrequencyIsZero) {
  cartesian_impedance::Constraints constraints;
  EXPECT_THAT(CreateAdmittanceController(
                  kNumJoints, /*control_frequency_hz=*/0.0, constraints),
              StatusIs(absl::StatusCode::kFailedPrecondition));
}

}  // namespace
}  // namespace intrinsic::icon
