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


#include "intrinsic/icon/control/primitives/force_control/force_primitive_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_primitive_info.h"
#include "intrinsic/icon/actions/force_trajectory_primitive_info.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/manipulation/skills/force/contact_stiffness.pb.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "protobuf-matchers/protocol-buffer-matchers.h"

namespace intrinsic::icon::force_primitive {

namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic_proto::force::Direction;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::intrinsic_proto::manipulation::skills::ContactStiffnessParams;
using ::protobuf_matchers::EqualsProto;
using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::ValuesIn;

struct DirectionTestParams {
  std::string test_name;
  Direction direction;
  eigenmath::Vector3d expected_direction;
  std::optional<std::string> expected_error_message;
};

using UnitDirectionFromProtoTest = TestWithParam<DirectionTestParams>;

TEST_P(UnitDirectionFromProtoTest, ReturnsExpectedDirection) {
  const DirectionTestParams& test_params = GetParam();

  ASSERT_OK_AND_ASSIGN(eigenmath::Vector3d direction,
                       UnitDirectionFromProto(test_params.direction));

  EXPECT_EQ(direction.norm(), 1.0);
  EXPECT_EQ(direction, test_params.expected_direction);
}

INSTANTIATE_TEST_SUITE_P(
    UnitDirectionFromProtoTests, UnitDirectionFromProtoTest,
    ValuesIn<DirectionTestParams>({
        {
            .test_name = "axis_z",
            .direction = ParseTextProtoOrDie(R"pb(axis: Z)pb"),
            .expected_direction = eigenmath::Vector3d::UnitZ(),
        },
        {
            .test_name = "axis_y",
            .direction = ParseTextProtoOrDie(R"pb(axis: Y)pb"),
            .expected_direction = eigenmath::Vector3d::UnitY(),
        },
        {
            .test_name = "axis_x",
            .direction = ParseTextProtoOrDie(R"pb(axis: X)pb"),
            .expected_direction = eigenmath::Vector3d::UnitX(),
        },
        {
            .test_name = "axis_minus_z",
            .direction = ParseTextProtoOrDie(R"pb(axis: MINUS_Z)pb"),
            .expected_direction = -eigenmath::Vector3d::UnitZ(),
        },
        {
            .test_name = "axis_minus_y",
            .direction = ParseTextProtoOrDie(R"pb(axis: MINUS_Y)pb"),
            .expected_direction = -eigenmath::Vector3d::UnitY(),
        },
        {
            .test_name = "axis_minus_x",
            .direction = ParseTextProtoOrDie(R"pb(axis: MINUS_X)pb"),
            .expected_direction = -eigenmath::Vector3d::UnitX(),
        },
        {
            .test_name = "unit_vector",
            .direction = ParseTextProtoOrDie(R"pb(vector { x: 1.0 })pb"),
            .expected_direction = eigenmath::Vector3d::UnitX(),
        },
        {
            .test_name = "vector_is_normalized",
            .direction = ParseTextProtoOrDie(R"pb(vector { x: 2.0 })pb"),
            .expected_direction = eigenmath::Vector3d::UnitX(),
        },
        {
            .test_name = "arbitrary_vector_is_normalized",
            .direction = ParseTextProtoOrDie(R"pb(vector {
                                                    x: -1.0
                                                    y: 1.0
                                                    z: 1.0
                                                  })pb"),
            .expected_direction = {-1.0 / std::sqrt(3.0), 1.0 / std::sqrt(3.0),
                                   1.0 / std::sqrt(3.0)},
        },
    }),
    [](const TestParamInfo<UnitDirectionFromProtoTest::ParamType>& info) {
      return info.param.test_name;
    });

using UnitDirectionFromProtoErrorsTest = TestWithParam<DirectionTestParams>;

TEST_P(UnitDirectionFromProtoErrorsTest, ReturnsExpectedError) {
  const DirectionTestParams& test_params = GetParam();

  EXPECT_THAT(UnitDirectionFromProto(test_params.direction),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr(*test_params.expected_error_message)));
}

INSTANTIATE_TEST_SUITE_P(
    UnitDirectionFromProtoErrorsTests, UnitDirectionFromProtoErrorsTest,
    ValuesIn<DirectionTestParams>({
        {
            .test_name = "direction_not_set",
            .direction = Direction(),
            .expected_error_message = "Invalid direction",
        },
        {
            .test_name = "translational_axis_not_set",
            .direction = ParseTextProtoOrDie(R"pb(axis: NOT_SET)pb"),
            .expected_error_message = "Invalid translational axis",
        },
        {
            .test_name = "zero_norm_vector",
            .direction = ParseTextProtoOrDie(R"pb(vector {
                                                    x: 0.0
                                                    y: 0.0
                                                    z: 0.0
                                                  })pb"),
            .expected_error_message =
                "Motion direction cannot have a zero norm",
        },
    }),
    [](const TestParamInfo<UnitDirectionFromProtoErrorsTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(InertiaFromProtoTest, ReturnsExpectedInertia) {
  const ForceControlSettings settings = ParseTextProtoOrDie(R"pb(
    virtual_translational_inertia: 1.0
    virtual_rotational_inertia: 2.0
  )pb");

  const eigenmath::Matrix6d inertia = VirtualInertiaFromSettings(settings);
  EXPECT_TRUE(inertia.isDiagonal());
  EXPECT_THAT(inertia.diagonal().head<3>(), ElementsAre(1.0, 1.0, 1.0));
  EXPECT_THAT(inertia.diagonal().tail<3>(), ElementsAre(2.0, 2.0, 2.0));
}

struct ContactStiffnessTestParams {
  std::string test_name;
  ContactStiffnessParams stiffness;
  double expected_stiffness;
};

using ContactStiffnessTest = TestWithParam<ContactStiffnessTestParams>;

TEST_P(ContactStiffnessTest, ReturnsExpectedStiffness) {
  const ContactStiffnessTestParams& test_params = GetParam();

  ASSERT_OK_AND_ASSIGN(const double stiffness,
                       GetEnvironmentStiffness(test_params.stiffness));
  EXPECT_EQ(stiffness, test_params.expected_stiffness);
}

INSTANTIATE_TEST_SUITE_P(
    ContactStiffnessTests, ContactStiffnessTest,
    ValuesIn<ContactStiffnessTestParams>({
        {
            .test_name = "mechanical_stiffness_at_contact_set",
            .stiffness = ParseTextProtoOrDie(
                R"pb(mechanical_stiffness_at_contact: 100.0)pb"),
            .expected_stiffness = 100.0,
        },
        {
            .test_name = "low_stiffness",
            .stiffness = ParseTextProtoOrDie(
                R"pb(default_contact_stiffness: CONTACT_STIFFNESS_LOW)pb"),
            .expected_stiffness = 5000.0,
        },
        {
            .test_name = "medium_stiffness",
            .stiffness = ParseTextProtoOrDie(
                R"pb(default_contact_stiffness: CONTACT_STIFFNESS_MEDIUM)pb"),
            .expected_stiffness = 60000.0,
        },
        {
            .test_name = "high_stiffness",
            .stiffness = ParseTextProtoOrDie(
                R"pb(default_contact_stiffness: CONTACT_STIFFNESS_HIGH)pb"),
            .expected_stiffness = 100000.0,
        },
    }),
    [](const TestParamInfo<ContactStiffnessTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(ContactStiffnessTest, ReturnsErrorForUnspecifiedStiffness) {
  const ContactStiffnessParams stiffness = ParseTextProtoOrDie(
      R"pb(default_contact_stiffness: CONTACT_STIFFNESS_UNSPECIFIED)pb");

  EXPECT_THAT(
      GetEnvironmentStiffness(stiffness),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr("No default contact stiffness found in the parameters")));
}

TEST(ContactStiffnessTest, ReturnsErrorForEmptyStiffness) {
  EXPECT_THAT(
      GetEnvironmentStiffness(ContactStiffnessParams()),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("No environment stiffness set in the parameters")));
}

TEST(GetActionTypeNameTest, ReturnsForcePrimitiveActionTypeName) {
  EXPECT_THAT(GetActionTypeName(ParseTextProtoOrDie(R"pb(
                make_contact {}
              )pb")),
              IsOkAndHolds(ForcePrimitiveInfo::kActionTypeName));
  EXPECT_THAT(GetActionTypeName(ParseTextProtoOrDie(R"pb(
                apply_force {}
              )pb")),
              IsOkAndHolds(ForcePrimitiveInfo::kActionTypeName));
  EXPECT_THAT(GetActionTypeName(ParseTextProtoOrDie(R"pb(
                align_rotation_with_frame {}
              )pb")),
              IsOkAndHolds(ForcePrimitiveInfo::kActionTypeName));
  EXPECT_THAT(GetActionTypeName(ParseTextProtoOrDie(R"pb(
                hold {}
              )pb")),
              IsOkAndHolds(ForcePrimitiveInfo::kActionTypeName));
}

TEST(GetActionTypeNameTest, ReturnsForceTrajectoryPrimitiveActionTypeName) {
  EXPECT_THAT(GetActionTypeName(ParseTextProtoOrDie(R"pb(
                push {}
              )pb")),
              IsOkAndHolds(ForceTrajectoryPrimitiveInfo::kActionTypeName));
}

TEST(GetActionTypeNameTest, ReturnsErrorForEmptyPrimitive) {
  EXPECT_THAT(GetActionTypeName(intrinsic_proto::force::AllForcePrimitives()),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Force primitive is not supported")));
}

struct SetForcePrimitiveTestParams {
  std::string test_name;
  intrinsic_proto::force::AllForcePrimitives primitive;
  intrinsic_proto::icon::actions::proto::ForcePrimitiveFixedParams
      expected_action_params;
};

using SetForcePrimitiveTest = TestWithParam<SetForcePrimitiveTestParams>;

TEST_P(SetForcePrimitiveTest, SetsForcePrimitive) {
  const SetForcePrimitiveTestParams& test_params = GetParam();

  intrinsic_proto::icon::actions::proto::ForcePrimitiveFixedParams
      action_params;

  ASSERT_OK(SetForcePrimitive(test_params.primitive, action_params));
  EXPECT_THAT(action_params, EqualsProto(test_params.expected_action_params));
}

INSTANTIATE_TEST_SUITE_P(
    SetForcePrimitiveTests, SetForcePrimitiveTest,
    ValuesIn<SetForcePrimitiveTestParams>({
        {
            .test_name = "make_contact",
            .primitive = ParseTextProtoOrDie(R"pb(
              make_contact { motion_direction { axis: Z } }
            )pb"),
            .expected_action_params = ParseTextProtoOrDie(R"pb(
              force_primitive { make_contact { motion_direction { axis: Z } } }
            )pb"),
        },
        {
            .test_name = "apply_force",
            .primitive = ParseTextProtoOrDie(R"pb(
              apply_force {
                forces {
                  direction { axis: Z }
                  force: 10.0
                }

              }
            )pb"),
            .expected_action_params = ParseTextProtoOrDie(R"pb(
              force_primitive {
                apply_force {
                  forces {
                    direction { axis: Z }
                    force: 10.0
                  }
                }
              }
            )pb"),
        },
        {
            .test_name = "align_rotation_with_frame",
            .primitive = ParseTextProtoOrDie(R"pb(
              align_rotation_with_frame {
                reference_frame { reference: { id: "my_frame" } }
              }
            )pb"),
            .expected_action_params = ParseTextProtoOrDie(R"pb(
              force_primitive {
                align_rotation_with_frame {
                  reference_frame { reference: { id: "my_frame" } }
                }
              }
            )pb"),
        },
        {
            .test_name = "push",
            .primitive = ParseTextProtoOrDie(R"pb(
              push { motion_direction { axis: Z } }
            )pb"),
            .expected_action_params = ParseTextProtoOrDie(R"pb(
              force_trajectory_primitive {
                push { motion_direction { axis: Z } }
              }
            )pb"),
        },
        {
            .test_name = "hold",
            .primitive = ParseTextProtoOrDie(R"pb(
              hold {}
            )pb"),
            .expected_action_params = ParseTextProtoOrDie(R"pb(
              force_primitive { hold {} }
            )pb"),
        },
    }),
    [](const TestParamInfo<SetForcePrimitiveTest::ParamType>& info) {
      return info.param.test_name;
    });

}  // namespace

}  // namespace intrinsic::icon::force_primitive
