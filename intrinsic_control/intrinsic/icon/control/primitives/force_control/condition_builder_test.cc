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

#include "intrinsic/icon/control/primitives/force_control/condition_builder.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <variant>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_format.h"
#include "absl/strings/substitute.h"
#include "internal/testing.h"
#include "intrinsic/icon/actions/cartesian_admittance_info.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/cc_client/client_utils.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/util/proto/parse_text_proto.h"

namespace intrinsic::icon::force_primitive {

template <class Sink>
void AbslStringify(Sink& sink, const Condition& condition) {
  std::visit([&sink](const auto& condition) { absl::Format(&sink, condition); },
             condition);
}

template <class Sink>
void AbslStringify(Sink& sink, const Comparison& condition) {
  absl::Format(&sink, condition);
}

template <class Sink>
void AbslStringify(Sink& sink, const ConjunctionCondition& condition) {
  absl::Format(&sink, condition);
}

namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic_proto::force::AllForcePrimitives;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::VariantWith;

std::string DefaultMaxAbsErrorStr() {
  return absl::StrFormat("%.17g", kDefaultMaxAbsError);
}

ForceControlSettings MakeForceControlSettings() {
  return ParseTextProtoOrDie(R"pb(
    excessive_force_threshold: 50.0
    excessive_torque_threshold: 20.0
    virtual_translational_inertia: 10.0
    virtual_rotational_inertia: 5.0
    sensed_wrench_deadband { x: 2.0 y: 2.0 z: 1.0 rx: 1.0 ry: 1.0 rz: 1.0 }
  )pb");
}

AllForcePrimitives MakeContactPrimitive() {
  return ParseTextProtoOrDie(R"pb(
    make_contact {
      motion_direction { axis: Z }
      max_contact_force: 10.0
    }
  )pb");
}

AllForcePrimitives MakeApplyForcePrimitive() {
  return ParseTextProtoOrDie(R"pb(
    apply_force {
      forces {
        direction { axis: Z }
        force: 10.0
      }
      forces {
        direction { axis: X }
        force: 5.0
      }
      forces {
        direction { axis: Y }
        force: 20.0
      }
    }
  )pb");
}

AllForcePrimitives MakePushPrimitive() {
  return ParseTextProtoOrDie(R"pb(
    push {
      motion_direction { axis: X }
      push_force: 10.0
      rotational_oscillation {}
      translational_oscillation {}
    }
  )pb");
}

AllForcePrimitives MakeAlignRotationWithFramePrimitive() {
  return ParseTextProtoOrDie(R"pb(
    align_rotation_with_frame {
      reference_frame { task_frame {} }
      force {
        force: 10.0
        direction { axis: Z }
      }
    }
  )pb");
}

TEST(ConditionBuilderTest, BuildIconCondition) {
  ForceControlSettings settings = MakeForceControlSettings();

  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             comparison {
                               state_variable_name: "intrinsic.is_done"
                               operation: EQUAL
                               bool_value: true
                               max_abs_error: $0
                             }
                           }
                         )pb",
                         DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), settings));

  EXPECT_THAT(condition, VariantWith<Comparison>(Eq(IsDone())))
      << "actual: " << ToProto(condition)
      << "\nexpected: " << ToProto(IsDone());
}

TEST(ConditionBuilderTest, BuildIconConditionWithComponentErrorStateVariables) {
  ForceControlSettings settings = MakeForceControlSettings();

  for (absl::string_view var_name : {
           CartesianAdmittanceInfo::kReferencePositionErrorInDirection1,
           CartesianAdmittanceInfo::kReferencePositionErrorInDirection2,
           CartesianAdmittanceInfo::kReferencePositionErrorInDirection3,
           CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis1,
           CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis2,
           CartesianAdmittanceInfo::kReferenceOrientationErrorAboutAxis3,
       }) {
    ASSERT_OK_AND_ASSIGN(icon::Condition condition,
                         BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                                            R"pb(
                                              icon_condition {
                                                comparison {
                                                  state_variable_name: "$0"
                                                  operation: APPROX_EQUAL
                                                  double_value: 0.0
                                                  max_abs_error: 0.0002
                                                }
                                              }
                                            )pb",
                                            var_name)),
                                        MakeContactPrimitive(), settings));

    EXPECT_THAT(condition,
                VariantWith<Comparison>(Eq(IsApprox(var_name, 0.0, 0.0002))));
  }
}

TEST(ConditionBuilderTest, FailsOnUnsupportedCondition) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             comparison {
                               state_variable_name: "not_supported"
                               operation: EQUAL
                               bool_value: true
                               max_abs_error: $0
                             }
                           }
                         )pb",
                         DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Unsupported state variable: not_supported")));
}

class ValidStateVariablePathTest
    : public ::testing::TestWithParam<std::string> {};

TEST_P(ValidStateVariablePathTest, BuildIconConditionWithStateVariablePath) {
  const std::string state_variable_name = GetParam();
  ForceControlSettings settings = MakeForceControlSettings();
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             comparison {
                               state_variable_name: "$0"
                               operation: EQUAL
                               bool_value: true
                               max_abs_error: $1
                             }
                           }
                         )pb",
                         state_variable_name, DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), settings));

  EXPECT_THAT(condition,
              VariantWith<Comparison>(Eq(IsTrue(state_variable_name))))
      << "actual: " << ToProto(condition)
      << "\nexpected: " << ToProto(IsDone());
}

INSTANTIATE_TEST_SUITE_P(
    ConditionBuilderTest, ValidStateVariablePathTest,
    ::testing::Values("@some_part.ADIOPart.di.block_name[1]", "@v",
                      "@someVariable.a[2].b", "@some_variable[3].c[4].d[5]",
                      "@some_very_very_long_variable_name", "@variable1[6]",
                      "@data[7]"));

class InvalidStateVariablePathTest
    : public ::testing::TestWithParam<std::string> {};

TEST_P(InvalidStateVariablePathTest, FailsOnIncorrectStateVariablePath) {
  const std::string state_variable_name = GetParam();
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             comparison {
                               state_variable_name: "$0"
                               operation: EQUAL
                               bool_value: true
                               max_abs_error: $1
                             }
                           }
                         )pb",
                         state_variable_name, DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr(absl::Substitute("Unsupported state variable: $0",
                                          state_variable_name))));
}

INSTANTIATE_TEST_SUITE_P(
    ConditionBuilderTest, InvalidStateVariablePathTest,
    ::testing::Values("does_not_start_in_at", "%wrong_prefix",
                      "wrong/separator", "@.leading.dot",
                      "@1starts.with.number", "@_starts_with_underscore",
                      "@illegal.character$", "@illegal_character?",
                      "@empty_array[]", "@negative_index[-1]",
                      "@letter_as_index[o]", "@double_index[2.5]",
                      "@illegal_space[ 3]", "@[4]", "@[5]leading_index",
                      "@no_closed_bracked[6", "@no_open_bracket7]", "@ "));

TEST(ConditionBuilderTest, FailsOnUnsupportedConjunctionCondition) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             conjunction_condition {
                               operation: ALL_OF
                               conditions {
                                 comparison {
                                   state_variable_name: "intrinsic.is_done"
                                   operation: EQUAL
                                   bool_value: true
                                   max_abs_error: $0
                                 }
                               }
                               conditions {
                                 comparison {
                                   state_variable_name: "not_supported"
                                   operation: EQUAL
                                   bool_value: true
                                   max_abs_error: $1
                                 }
                               }
                             }
                           }
                         )pb",
                         DefaultMaxAbsErrorStr(), DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Unsupported state variable: not_supported")));
}

TEST(ConditionBuilderTest, FailsOnUnsupportedNegatedCondition) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(absl::Substitute(
                         R"pb(
                           icon_condition {
                             negated_condition {
                               condition {
                                 comparison {
                                   state_variable_name: "not_supported"
                                   operation: EQUAL
                                   bool_value: true
                                   max_abs_error: $1
                                 }
                               }
                             }
                           }
                         )pb",
                         DefaultMaxAbsErrorStr(), DefaultMaxAbsErrorStr())),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Unsupported state variable: not_supported")));
}

TEST(InContactTests, BuildForMakeContact) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       in_contact {}
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForce,
                  Comparison::FloatOperator::kGreaterThan, 4.0)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)));
}

TEST(InContactTests, BuildForApplyForce) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       in_contact {}
                     )pb"),
                     MakeApplyForcePrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection1,
                  Comparison::FloatOperator::kGreaterThan, 4.0),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection2,
                  Comparison::FloatOperator::kGreaterThan, 4.0),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection3,
                  Comparison::FloatOperator::kGreaterThan, 4.0)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(InContactTests, FailsForApplyForceWithNoForces) {
  const AllForcePrimitives apply_force_primitive = ParseTextProtoOrDie(R"pb(
    apply_force {}
  )pb");
  EXPECT_THAT(BuildCondition(ParseTextProtoOrDie(R"pb(
                               in_contact {}
                             )pb"),
                             apply_force_primitive, MakeForceControlSettings()),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("ApplyForce must have at least one force")));
}

TEST(ForceReachedTests, BuildForMakeContact) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       force_reached {}
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForce,
                  Comparison::FloatOperator::kGreaterThan, 9.5)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(ForceReachedTests, BuildForApplyForce) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       force_reached {}
                     )pb"),
                     MakeApplyForcePrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection1,
                  Comparison::FloatOperator::kGreaterThan, 9.5),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection2,
                  Comparison::FloatOperator::kGreaterThan, 4.75),
       Comparison(CartesianAdmittanceInfo::kSensedForceInDirection3,
                  Comparison::FloatOperator::kGreaterThan, 19.0)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(ForceReachedTests, BuildForPush) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       force_reached {}
                     )pb"),
                     MakePushPrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForce,
                  Comparison::FloatOperator::kGreaterThan, 9.5)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(ForceReachedTests, BuildForAlignRotationWithFrame) {
  ASSERT_OK_AND_ASSIGN(icon::Condition condition,
                       BuildCondition(ParseTextProtoOrDie(R"pb(
                                        force_reached {}
                                      )pb"),
                                      MakeAlignRotationWithFramePrimitive(),
                                      MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
                  Comparison::FloatOperator::kGreaterThan, 0.05),
       Comparison(CartesianAdmittanceInfo::kSensedForce,
                  Comparison::FloatOperator::kGreaterThan, 9.5)});

  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(ForceReachedTests, FailsForApplyForceWithNoForces) {
  const AllForcePrimitives apply_force_primitive = ParseTextProtoOrDie(R"pb(
    apply_force {}
  )pb");
  EXPECT_THAT(BuildCondition(ParseTextProtoOrDie(R"pb(
                               force_reached {}
                             )pb"),
                             apply_force_primitive, MakeForceControlSettings()),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("ApplyForce must have at least one force")));
}

TEST(TimeoutTests, Builds) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       timeout { timeout_seconds: 10 }
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()));

  const Comparison expected_condition(
      CartesianAdmittanceInfo::kActionElapsedTimeSeconds,
      Comparison::FloatOperator::kGreaterThan, 10.0);
  EXPECT_THAT(condition, VariantWith<Comparison>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(TimeoutTests, FailsOnInvalidTimeout) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       timeout { timeout_seconds: 0 }
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Timeout must be greater than zero seconds")));
}

TEST(LatchDetectedTests, BuildsWithDefaultValues) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       latch_detected {}
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()));

  const Comparison expected_condition(
      CartesianAdmittanceInfo::kMaximumTranslationalDisplacementInWindow,
      Comparison::FloatOperator::kLessThan, 1.0e-3);
  EXPECT_THAT(condition, VariantWith<Comparison>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(LatchDetectedTests, FailsOnInvalidMinimumDisplacement) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       latch_detected { minimum_displacement_m: 0.0 }
                     )pb"),
                     MakeContactPrimitive(), MakeForceControlSettings()),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr(
              "Minimum displacement must be greater than zero. Value: 0")));
}

TEST(CartesianTargetReachedTests, BuildsWithPositionMode) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       cartesian_target_reached { mode: POSITION }
                     )pb"),
                     MakeAlignRotationWithFramePrimitive(),
                     MakeForceControlSettings()));

  const Comparison expected_condition(
      CartesianAdmittanceInfo::kReferencePositionError,
      Comparison::FloatOperator::kLessThan, 1.0e-3);
  EXPECT_THAT(condition, VariantWith<Comparison>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(CartesianTargetReachedTests, BuildsWithOrientationMode) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       cartesian_target_reached { mode: ORIENTATION }
                     )pb"),
                     MakeAlignRotationWithFramePrimitive(),
                     MakeForceControlSettings()));

  const Comparison expected_condition(
      CartesianAdmittanceInfo::kReferenceOrientationError,
      Comparison::FloatOperator::kLessThan, 3.0 / 180.0 * M_PI);
  EXPECT_THAT(condition, VariantWith<Comparison>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(CartesianTargetReachedTests, BuildsWithPositionAndOrientationMode) {
  ASSERT_OK_AND_ASSIGN(
      icon::Condition condition,
      BuildCondition(
          ParseTextProtoOrDie(R"pb(
            cartesian_target_reached { mode: POSITION_AND_ORIENTATION }
          )pb"),
          MakeAlignRotationWithFramePrimitive(), MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kReferencePositionError,
                  Comparison::FloatOperator::kLessThan, 1.0e-3),
       Comparison(CartesianAdmittanceInfo::kReferenceOrientationError,
                  Comparison::FloatOperator::kLessThan, 3.0 / 180.0 * M_PI)});
  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(CartesianTargetReachedTests, BuildsWithCustomThresholds) {
  ASSERT_OK_AND_ASSIGN(icon::Condition condition,
                       BuildCondition(ParseTextProtoOrDie(R"pb(
                                        cartesian_target_reached {
                                          mode: POSITION_AND_ORIENTATION
                                          position_error_threshold_m: 1.0
                                          orientation_error_threshold_rad: 0.1
                                        }
                                      )pb"),
                                      MakeAlignRotationWithFramePrimitive(),
                                      MakeForceControlSettings()));

  const ConjunctionCondition expected_condition(
      ConjunctionCondition::Operation::kAllOf,
      {Comparison(CartesianAdmittanceInfo::kReferencePositionError,
                  Comparison::FloatOperator::kLessThan, 1.0),
       Comparison(CartesianAdmittanceInfo::kReferenceOrientationError,
                  Comparison::FloatOperator::kLessThan, 0.1)});
  EXPECT_THAT(condition,
              VariantWith<ConjunctionCondition>(Eq(expected_condition)))
      << ToProto(condition);
}

TEST(CartesianTargetReachedTests, FailsOnInvalidPositionThreshold) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       cartesian_target_reached {
                         mode: POSITION
                         position_error_threshold_m: 0.0
                       }
                     )pb"),
                     MakeAlignRotationWithFramePrimitive(),
                     MakeForceControlSettings()),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr(
              "Position error threshold must be greater than zero. Value: 0")));
}

TEST(CartesianTargetReachedTests, FailsOnInvalidOrientationThreshold) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       cartesian_target_reached {
                         mode: POSITION
                         orientation_error_threshold_rad: 0.0
                       }
                     )pb"),
                     MakeAlignRotationWithFramePrimitive(),
                     MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Orientation error threshold must be greater than "
                         "zero. Value: 0")));
}

TEST(CartesianTargetReachedTests, FailsOnInvalidForcePrimitive) {
  EXPECT_THAT(
      BuildCondition(ParseTextProtoOrDie(R"pb(
                       cartesian_target_reached {}
                     )pb"),
                     MakeApplyForcePrimitive(), MakeForceControlSettings()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("CartesianTargetReached condition is only supported "
                         "for AlignRotationWithFrame")));
}

}  // namespace

}  // namespace intrinsic::icon::force_primitive
