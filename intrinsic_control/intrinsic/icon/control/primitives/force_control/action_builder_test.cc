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

#include "intrinsic/icon/control/primitives/force_control/action_builder.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/cartesian_admittance_info.h"
#include "intrinsic/icon/actions/cartesian_impedance.pb.h"
#include "intrinsic/icon/actions/cartesian_impedance_reference_generators.pb.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_primitive_info.h"
#include "intrinsic/icon/control/primitives/force_control/proto/controller_params.pb.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/proto/cart_space.pb.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/icon/proto/eigen_conversion.h"
#include "intrinsic/kinematics/types/joint_limits.pb.h"
#include "intrinsic/manipulation/skills/force/contact_stiffness.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "protobuf-matchers/protocol-buffer-matchers.h"

namespace intrinsic::icon::force_primitive {
namespace {

inline constexpr double kDoubleEpsilon = 1e-6;

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic::eigenmath::testing::EigenMatrixNear;
using ::intrinsic::eigenmath::testing::IsApprox;
using ::intrinsic_proto::force::AlignRotationWithFrame;
using ::intrinsic_proto::force::ApplyForce;
using ::intrinsic_proto::force::ControllerParams;
using ::intrinsic_proto::force::Hold;
using ::intrinsic_proto::force::MakeContact;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::intrinsic_proto::icon::actions::proto::CartesianImpedanceParameters;
using ::intrinsic_proto::icon::actions::proto::ReferenceGenerators;
using ::intrinsic_proto::icon::actions::proto::StateVariableConfiguration;
using ::intrinsic_proto::icon::actions::proto::TaskParams;
using ::protobuf_matchers::EqualsProto;
using ::testing::Bool;
using ::testing::Combine;
using ::testing::DoubleNear;
using ::testing::Each;
using ::testing::ElementsAre;
using ::testing::ElementsAreArray;
using ::testing::HasSubstr;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::ValuesIn;

ForceControlSettings MakeForceControlSettings(
    bool use_impedance_control = false) {
  ForceControlSettings settings = ParseTextProtoOrDie(R"pb(
    excessive_force_threshold: 50.0
    excessive_torque_threshold: 20.0
    virtual_translational_inertia: 10.0
    virtual_rotational_inertia: 5.0
    sensed_wrench_deadband { x: 2.0 y: 2.0 z: 1.0 rx: 1.0 ry: 1.0 rz: 1.0 }
  )pb");
  settings.set_use_impedance_control(use_impedance_control);
  return settings;
}

intrinsic_proto::JointLimits MakeDefaultJointLimits() {
  return ParseTextProtoOrDie(R"pb(
    min_position: { values: -1.0 }
    max_position: { values: 1.0 }
    max_velocity: { values: 2.0 }
    max_acceleration: { values: 3.0 }
    max_jerk: { values: 4.0 }
  )pb");
}

intrinsic_proto::icon::CartesianLimits MakeDefaultCartesianLimits() {
  return ParseTextProtoOrDie(R"pb(
    min_translational_position: -1.0
    min_translational_position: -2.0
    min_translational_position: -3.0
    max_translational_position: 1.0
    max_translational_position: 2.0
    max_translational_position: 3.0
    max_translational_velocity: 4.0
    max_translational_velocity: 5.0
    max_translational_velocity: 6.0
    max_translational_acceleration: 7.0
    max_translational_acceleration: 8.0
    max_translational_acceleration: 9.0
    max_translational_jerk: 10.0
    max_translational_jerk: 11.0
    max_translational_jerk: 12.0
    max_rotational_velocity: 13.0
    max_rotational_acceleration: 14.0
    max_rotational_jerk: 15.0
  )pb");
}

TaskParams MakeDefaultTaskParams(
    bool include_joint_limits = false, bool include_cartesian_limits = false,
    bool set_unspecified_contact_stiffness = false) {
  TaskParams params = ParseTextProtoOrDie(R"pb(
    robot_tip_t_robot_tool {
      position { x: 0.0 y: 0.0 z: 0.2 }
      orientation { w: 1.0 }
    }
    robot_base_t_task {
      position { x: 1.0 y: 0.2 z: 0.3 }
      orientation { w: 1.0 }
    }
    environment_stiffness: { mechanical_stiffness_at_contact: 10000.0 }
  )pb");
  if (include_joint_limits) {
    *params.mutable_joint_limits() = MakeDefaultJointLimits();
  }
  if (include_cartesian_limits) {
    *params.mutable_cartesian_limits() = MakeDefaultCartesianLimits();
  }
  if (set_unspecified_contact_stiffness) {
    *params.mutable_environment_stiffness() = ParseTextProtoOrDie(
        R"pb(default_contact_stiffness: CONTACT_STIFFNESS_UNSPECIFIED)pb");
  }
  return params;
}

TEST(ForcePrimitiveTest, FailsOnMissingPrimitive) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  EXPECT_THAT(BuildParams(params),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Force primitive not set.")));
}

struct MakeContactTestParams {
  std::string test_name;
  MakeContact make_contact;
  std::optional<ControllerParams> controller_params = std::nullopt;
  std::vector<double> expected_stiffness;
  intrinsic_proto::icon::Wrench expected_wrench;
  eigenmath::Vector3d expected_force_direction;
  std::optional<eigenmath::Vector6d> expected_wrench_selection_matrix_diagonal =
      std::nullopt;
};

using MakeContactTest = TestWithParam<std::tuple<MakeContactTestParams, bool>>;

TEST_P(MakeContactTest, MakeContactBuildsCorrectParameters) {
  const MakeContactTestParams& test_params =
      std::get<MakeContactTestParams>(GetParam());
  const bool use_impedance_control = std::get<bool>(GetParam());
  ForcePrimitiveInfo::FixedParams params;
  ForceControlSettings force_control_settings =
      MakeForceControlSettings(use_impedance_control);
  const TaskParams task_params = MakeDefaultTaskParams(
      /*include_joint_limits=*/false, /*include_cartesian_limits=*/false,
      use_impedance_control);
  *params.mutable_force_primitive()->mutable_make_contact() =
      test_params.make_contact;
  if (test_params.controller_params.has_value()) {
    *params.mutable_force_primitive()
         ->mutable_make_contact()
         ->mutable_controller_params() = *test_params.controller_params;
  }
  *params.mutable_force_control_settings() = force_control_settings;
  *params.mutable_task_params() = task_params;

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.cartesian_target().tool_reference_wrench(),
              EqualsProto(test_params.expected_wrench));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_TRUE(actual_stiffness.isDiagonal());
  EXPECT_THAT(actual_stiffness.diagonal(),
              ElementsAreArray(test_params.expected_stiffness));

  // The following tests are not specific to MakeContact, they are common to all
  // force primitives.

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_damping,
      FromProto(impedance_params.cartesian_target().cartesian_damping()));
  EXPECT_TRUE(actual_damping.isDiagonal());

  if (use_impedance_control) {
    // When using impedance control we do not implement the same stiffness
    // independent overdamping. Instead we simply critically damp the according
    // to the virtual dynamics but use default stiffness values for the motion
    // directions. In this test we alway use the same values.
    const double translational_stiffness =
        (test_params.controller_params.has_value() &&
                 test_params.controller_params
                     ->has_translational_stiffness_orthogonal_to_direction()
             ? test_params.controller_params
                   ->translational_stiffness_orthogonal_to_direction()
             : 300.0);
    const double rotational_stiffness =
        (test_params.controller_params.has_value() &&
                 test_params.controller_params
                     ->has_rotational_stiffness_orthogonal_to_direction()
             ? test_params.controller_params
                   ->rotational_stiffness_orthogonal_to_direction()
             : 300.0);
    const double expected_translational_damping =
        2 * std::sqrt(force_control_settings.virtual_translational_inertia() *
                      translational_stiffness);
    const double expected_rotational_damping =
        2 * std::sqrt(force_control_settings.virtual_rotational_inertia() *
                      rotational_stiffness);
    EXPECT_THAT(
        actual_damping.diagonal(),
        ElementsAre(DoubleNear(expected_translational_damping, kDoubleEpsilon),
                    DoubleNear(expected_translational_damping, kDoubleEpsilon),
                    DoubleNear(expected_translational_damping, kDoubleEpsilon),
                    DoubleNear(expected_rotational_damping, kDoubleEpsilon),
                    DoubleNear(expected_rotational_damping, kDoubleEpsilon),
                    DoubleNear(expected_rotational_damping, kDoubleEpsilon)));
  } else {
    // The damping is independent of the motion motion_direction and stiffness,
    // check it here against manually computed values with D = 2 * sqrt(M) *
    // sqrt(K_D + K_E)
    EXPECT_THAT(
        actual_damping.diagonal(),
        ElementsAre(670.34319568412138, 670.34319568412138, 670.34319568412138,
                    474.0042193905029, 474.0042193905029, 474.0042193905029));
  }

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_inertia,
      FromProto(
          impedance_params.cartesian_target().virtual_cartesian_inertia()));
  EXPECT_TRUE(actual_inertia.isDiagonal());
  // Matches the values in MakeForceControlSettings().
  EXPECT_THAT(actual_inertia.diagonal(),
              ElementsAre(10.0, 10.0, 10.0, 5.0, 5.0, 5.0));

  const ReferenceGenerators& reference_generators =
      impedance_params.reference_generators();
  EXPECT_TRUE(reference_generators.cartesian().has_simple_lowpass());
  EXPECT_FALSE(reference_generators.cartesian()
                   .simple_lowpass()
                   .has_lowpass_filter_constant());
  EXPECT_TRUE(reference_generators.nullspace().has_simple_lowpass());
  EXPECT_FALSE(reference_generators.nullspace()
                   .simple_lowpass()
                   .has_lowpass_filter_constant());
  EXPECT_THAT(
      impedance_params.algorithm_configuration().sensed_wrench_deadband(),
      EqualsProto(force_control_settings.sensed_wrench_deadband()));

  const StateVariableConfiguration& state_variable_configuration =
      impedance_params.state_variable_configuration();

  EXPECT_THAT(
      FromProto(state_variable_configuration.force_direction_1_in_task()),
      EigenMatrixNear(test_params.expected_force_direction, kDoubleEpsilon));

  EXPECT_EQ(
      state_variable_configuration.time_window_for_maximum_displacement_sec(),
      1.0);

  // Check the C++ type because task_params and cartesian_target use two
  // different proto message types.
  ASSERT_OK_AND_ASSIGN(
      const Pose3d actual_tip_t_target,
      FromProto(impedance_params.cartesian_target().robot_tip_t_robot_tool()));
  ASSERT_OK_AND_ASSIGN(Pose3d expected_tip_t_target,
                       FromProto(task_params.robot_tip_t_robot_tool()));
  EXPECT_THAT(actual_tip_t_target, IsApprox(expected_tip_t_target));

  ASSERT_OK_AND_ASSIGN(
      const Pose3d actual_robot_base_t_task,
      FromProto(impedance_params.cartesian_target().robot_base_t_task()));
  ASSERT_OK_AND_ASSIGN(Pose3d expected_robot_base_t_task,
                       FromProto(task_params.robot_base_t_task()));
  EXPECT_THAT(actual_robot_base_t_task, IsApprox(expected_robot_base_t_task));

  EXPECT_FALSE(
      impedance_params.constraints().has_enforce_cartesian_and_joint_limits());

  eigenmath::Matrix6d expected_wrench_selection =
      eigenmath::Matrix6d::Identity();
  if (test_params.expected_wrench_selection_matrix_diagonal.has_value()) {
    expected_wrench_selection =
        test_params.expected_wrench_selection_matrix_diagonal->asDiagonal();
  }

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_wrench_selection_matrix,
      FromProto(impedance_params.cartesian_target().wrench_selection_matrix()));
  EXPECT_THAT(actual_wrench_selection_matrix,
              IsApprox(expected_wrench_selection));

  EXPECT_FALSE(impedance_params.constraints().has_joint_limits());
  EXPECT_FALSE(impedance_params.constraints().has_cartesian_limits());
}

INSTANTIATE_TEST_SUITE_P(
    MakeContactTests, MakeContactTest,
    Combine(
        ValuesIn<MakeContactTestParams>({
            {
                .test_name = "InXAxis",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: X }
                  max_contact_force: 10.0
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(x: 10.0)pb"),
                .expected_force_direction = {1.0, 0.0, 0.0},
            },
            {
                .test_name = "InYAxis",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: Y }
                  max_contact_force: 9.0
                )pb"),
                .expected_stiffness = {300.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(y: 9.0)pb"),
                .expected_force_direction = {0.0, 1.0, 0.0},
            },
            {
                .test_name = "InZAxis",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: Z }
                  max_contact_force: 8.0
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 8.0)pb"),
                .expected_force_direction = {0.0, 0.0, 1.0},
            },
            {
                .test_name = "VectorXDirection",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { vector { x: 1.0 } }
                  max_contact_force: 10.0
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(x: 10.0)pb"),
                .expected_force_direction = {1.0, 0.0, 0.0},
            },
            {
                .test_name = "VectorYDirection",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { vector { y: 1.0 } }
                  max_contact_force: 10.0
                )pb"),
                .expected_stiffness = {300.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(y: 10.0)pb"),
                .expected_force_direction = {0.0, 1.0, 0.0},
            },
            {
                .test_name = "VectorZDirection",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { vector { z: 1.0 } }
                  max_contact_force: 10.0
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 10.0)pb"),
                .expected_force_direction = {0.0, 0.0, 1.0},
            },
            {
                .test_name = "InXAxisWithCustomControllerParams",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: X }
                  max_contact_force: 10.0
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  translational_stiffness_orthogonal_to_direction: 123.0
                  rotational_stiffness_orthogonal_to_direction: 456.0
                )pb"),
                .expected_stiffness = {0.0, 123.0, 123.0, 456.0, 456.0, 456.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(x: 10.0)pb"),
                .expected_force_direction = {1.0, 0.0, 0.0},
            },
            {
                .test_name = "InZWithNoCompliance",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: Z }
                  max_contact_force: 10.0
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_translational_compliance: {}
                  no_rotational_compliance: {}
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 10.0)pb"),
                .expected_force_direction = {0.0, 0.0, 1.0},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{0., 0., 1., 0., 0., 0.},
            },
            {
                .test_name = "InXWithNoTranslationalCompliance",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: X }
                  max_contact_force: 10.0
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_translational_compliance: {}
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(x: 10.0)pb"),
                .expected_force_direction = {1.0, 0.0, 0.0},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{1., 0., 0., 1., 1., 1.},
            },
            {
                .test_name = "InYWithNoRotationalCompliance",
                .make_contact = ParseTextProtoOrDie(R"pb(
                  motion_direction { axis: Y }
                  max_contact_force: 10.0
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_rotational_compliance: {}
                )pb"),
                .expected_stiffness = {300.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(y: 10.0)pb"),
                .expected_force_direction = {0.0, 1.0, 0.0},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{1., 1., 1., 0., 0., 0.},
            },
        }),
        Bool()),
    [](const TestParamInfo<std::tuple<MakeContactTestParams, bool>>& info) {
      return std::get<MakeContactTestParams>(info.param).test_name +
             (std::get<bool>(info.param) == true ? "_with_impedance_control"
                                                 : "_with_admittance_control");
    });

TEST(MakeContactTest, XZDirection) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { vector { x: 1.0 z: 1.0 } }
        max_contact_force: 10.0
      )pb");

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_EQ(impedance_params.cartesian_target().tool_reference_wrench().x(),
            7.0710678118654746);
  EXPECT_EQ(impedance_params.cartesian_target().tool_reference_wrench().z(),
            7.0710678118654746);

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_EQ(actual_stiffness, actual_stiffness.transpose());

  // Only do a basic check here, ComputeDirectionalStiffness has advanced tests.
  eigenmath::Vector6d motion_direction = eigenmath::Vector6d::Zero();
  motion_direction.head<3>() = eigenmath::Vector3d{1.0, 0.0, 1.0};
  EXPECT_THAT(actual_stiffness * motion_direction,
              Each(DoubleNear(0.0, kDoubleEpsilon)));
}

TEST(MakeContactTest, XZDirectionWithNoCompliance) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { vector { x: 1.0 z: 1.0 } }
        max_contact_force: 10.0
        controller_params {
          no_translational_compliance {}
          no_rotational_compliance {}
        }
      )pb");

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_EQ(impedance_params.cartesian_target().tool_reference_wrench().x(),
            7.0710678118654746);
  EXPECT_EQ(impedance_params.cartesian_target().tool_reference_wrench().z(),
            7.0710678118654746);

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_EQ(actual_stiffness, actual_stiffness.transpose());

  // Only do a basic check here, ComputeDirectionalStiffness has advanced tests.
  eigenmath::Vector6d motion_direction = eigenmath::Vector6d::Zero();
  motion_direction.head<3>() = eigenmath::Vector3d{1.0, 0.0, 1.0};
  EXPECT_THAT(actual_stiffness * motion_direction,
              Each(DoubleNear(0.0, kDoubleEpsilon)));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_wrench_selection_matrix,
      FromProto(impedance_params.cartesian_target().wrench_selection_matrix()));
  // The wrench in motion direction is selected.
  EXPECT_THAT(actual_wrench_selection_matrix * motion_direction,
              IsApprox(motion_direction, kDoubleEpsilon));
}

TEST(MakeContactTest, FailsOnZeroDirection) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { vector {} }
        max_contact_force: 10.0
      )pb");

  EXPECT_THAT(BuildParams(params),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Motion direction cannot have a zero norm.")));
}

TEST(MakeContactTest, FailsForEnvironmentStiffnessWithImpedanceControl) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() =
      MakeForceControlSettings(/*use_impedance_control*/ true);
  *params.mutable_task_params() = MakeDefaultTaskParams();

  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");

  EXPECT_THAT(
      BuildParams(params),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr(
              "The setting of environmental stiffness is only applicable to "
              "admittance control but the robot is using impedance control")));
}

TEST(MakeContactTest, DisableReferenceLowpass) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();
  params.set_disable_reference_lowpass_filter(true);

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  const ReferenceGenerators& reference_generators =
      impedance_params.reference_generators();
  EXPECT_TRUE(reference_generators.cartesian().has_simple_lowpass());
  EXPECT_EQ(reference_generators.cartesian()
                .simple_lowpass()
                .lowpass_filter_constant(),
            1.0);
  EXPECT_TRUE(reference_generators.nullspace().has_simple_lowpass());
  EXPECT_EQ(reference_generators.nullspace()
                .simple_lowpass()
                .lowpass_filter_constant(),
            1.0);
}

TEST(MakeContactTest, EnforceCartesianAndJointLimits) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  params.mutable_force_control_settings()
      ->set_enforce_cartesian_and_joint_limits(true);
  *params.mutable_task_params() = MakeDefaultTaskParams();

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_TRUE(
      impedance_params.constraints().enforce_cartesian_and_joint_limits());
}

TEST(MakeContactTest, WithJointLimits) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() =
      MakeDefaultTaskParams(/*include_joint_limits=*/true);

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.constraints().joint_limits(),
              EqualsProto(MakeDefaultJointLimits()));
}

TEST(MakeContactTest, WithCartesianLimits) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() =
      MakeDefaultTaskParams(/*include_joint_limits=*/false,
                            /*include_cartesian_limits=*/true);

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.constraints().cartesian_limits(),
              EqualsProto(MakeDefaultCartesianLimits()));
}

struct ContactStiffnessTestParams {
  std::string test_name;
  intrinsic_proto::manipulation::skills::ContactStiffnessParams
      stiffness_params;
  // The damping is independent of the motion motion_direction and stiffness,
  // check it against manually computed values with D = 2 * sqrt(M) *
  // sqrt(K_D + K_E) with K_D = 1234.0
  std::vector<double> expected_damping_diagonal;
};

using ContactStiffnessTest = TestWithParam<ContactStiffnessTestParams>;

TEST_P(ContactStiffnessTest, MakeContactComputesCorrectDamping) {
  const ContactStiffnessTestParams& test_params = GetParam();

  ForcePrimitiveInfo::FixedParams params;
  const ForceControlSettings force_control_settings =
      MakeForceControlSettings();
  TaskParams task_params = MakeDefaultTaskParams();
  *task_params.mutable_environment_stiffness() = test_params.stiffness_params;

  MakeContact make_contact = ParseTextProtoOrDie(R"pb(
    motion_direction { axis: Z }
    max_contact_force: 10.0
  )pb");
  *params.mutable_force_primitive()->mutable_make_contact() = make_contact;
  *params.mutable_force_control_settings() = force_control_settings;
  *params.mutable_task_params() = task_params;

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_damping,
      FromProto(impedance_params.cartesian_target().cartesian_damping()));
  EXPECT_TRUE(actual_damping.isDiagonal());

  EXPECT_THAT(actual_damping.diagonal(),
              ElementsAreArray(test_params.expected_damping_diagonal));
}

INSTANTIATE_TEST_SUITE_P(
    ContactStiffnessTests, ContactStiffnessTest,
    ValuesIn<ContactStiffnessTestParams>({
        {
            .test_name = "mechanical_stiffness_at_contact",
            .stiffness_params = ParseTextProtoOrDie(R"pb(
              mechanical_stiffness_at_contact: 10000.0
            )pb"),
            .expected_damping_diagonal = {670.34319568412138,
                                          670.34319568412138,
                                          670.34319568412138, 474.0042193905029,
                                          474.0042193905029, 474.0042193905029},
        },
        {
            .test_name = "low_stiffness",
            .stiffness_params = ParseTextProtoOrDie(R"pb(
              default_contact_stiffness: CONTACT_STIFFNESS_LOW
            )pb"),
            .expected_damping_diagonal = {499.3595898748718, 499.3595898748718,
                                          499.3595898748718, 353.10055225105498,
                                          353.10055225105498,
                                          353.10055225105498},
        },
        {
            .test_name = "medium_stiffness",
            .stiffness_params = ParseTextProtoOrDie(R"pb(
              default_contact_stiffness: CONTACT_STIFFNESS_MEDIUM
            )pb"),
            .expected_damping_diagonal =
                {1565.0431303960929, 1565.0431303960929, 1565.0431303960929,
                 1106.6526103524991, 1106.6526103524991, 1106.6526103524991},
        },
        {
            .test_name = "high_stiffness",
            .stiffness_params = ParseTextProtoOrDie(R"pb(
              default_contact_stiffness: CONTACT_STIFFNESS_HIGH
            )pb"),
            .expected_damping_diagonal =
                {2012.3021641890668, 2012.3021641890668, 2012.3021641890668,
                 1422.9125060944541, 1422.9125060944541, 1422.9125060944541},
        },
    }),
    [](const TestParamInfo<ContactStiffnessTest::ParamType>& info) {
      return info.param.test_name;
    });

struct ApplyForceTestParams {
  std::string test_name;
  ApplyForce apply_force;
  std::optional<ControllerParams> controller_params;
  eigenmath::Vector6d expected_stiffness;
  intrinsic_proto::icon::Wrench expected_wrench;
  std::vector<eigenmath::Vector3d> expected_force_directions;
  std::vector<eigenmath::Vector3d> expected_torque_axes;
  std::optional<std::string> expected_error_message;
  std::optional<eigenmath::Vector6d> expected_wrench_selection_matrix_diagonal;
};

using ApplyForceTest = TestWithParam<std::tuple<ApplyForceTestParams, bool>>;

TEST_P(ApplyForceTest, ApplyForceBuildsCorrectParameters) {
  const ApplyForceTestParams& test_case =
      std::get<ApplyForceTestParams>(GetParam());

  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_apply_force() =
      test_case.apply_force;
  if (test_case.controller_params.has_value()) {
    *params.mutable_force_primitive()
         ->mutable_apply_force()
         ->mutable_controller_params() = *test_case.controller_params;
  }
  const bool use_impedance_control = std::get<bool>(GetParam());
  *params.mutable_force_control_settings() = MakeForceControlSettings(
      /*use_impedance_control=*/std::get<bool>(GetParam()));
  *params.mutable_task_params() = MakeDefaultTaskParams(
      /*include_joint_limits=*/false, /*include_cartesian_limits=*/false,
      use_impedance_control);

  ASSERT_OK_AND_ASSIGN(CartesianAdmittanceInfo::FixedParams fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.cartesian_target().tool_reference_wrench(),
              EqualsProto(test_case.expected_wrench));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_TRUE(actual_stiffness.isDiagonal());
  EXPECT_THAT(actual_stiffness.diagonal(),
              EigenMatrixNear(test_case.expected_stiffness, kDoubleEpsilon));

  const StateVariableConfiguration& state_variable_configuration =
      impedance_params.state_variable_configuration();

  if (!test_case.expected_force_directions.empty()) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.force_direction_1_in_task()),
        EigenMatrixNear(test_case.expected_force_directions[0],
                        kDoubleEpsilon));
  }
  if (test_case.expected_force_directions.size() > 1) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.force_direction_2_in_task()),
        EigenMatrixNear(test_case.expected_force_directions[1],
                        kDoubleEpsilon));
  }
  if (test_case.expected_force_directions.size() > 2) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.force_direction_3_in_task()),
        EigenMatrixNear(test_case.expected_force_directions[2],
                        kDoubleEpsilon));
  }

  if (!test_case.expected_torque_axes.empty()) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.torque_axis_1_in_task()),
        EigenMatrixNear(test_case.expected_torque_axes[0], kDoubleEpsilon));
  }
  if (test_case.expected_torque_axes.size() > 1) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.torque_axis_2_in_task()),
        EigenMatrixNear(test_case.expected_torque_axes[1], kDoubleEpsilon));
  }
  if (test_case.expected_torque_axes.size() > 2) {
    EXPECT_THAT(
        FromProto(state_variable_configuration.torque_axis_3_in_task()),
        EigenMatrixNear(test_case.expected_torque_axes[2], kDoubleEpsilon));
  }

  EXPECT_EQ(
      state_variable_configuration.time_window_for_maximum_displacement_sec(),
      1.0);

  eigenmath::Matrix6d expected_wrench_selection =
      eigenmath::Matrix6d::Identity();
  if (test_case.expected_wrench_selection_matrix_diagonal.has_value()) {
    expected_wrench_selection =
        test_case.expected_wrench_selection_matrix_diagonal->asDiagonal();
  }

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_wrench_selection_matrix,
      FromProto(impedance_params.cartesian_target().wrench_selection_matrix()));
  EXPECT_THAT(actual_wrench_selection_matrix,
              IsApprox(expected_wrench_selection));
}

INSTANTIATE_TEST_SUITE_P(
    ApplyForceTests, ApplyForceTest,
    Combine(
        ValuesIn<ApplyForceTestParams>({
            {
                .test_name = "InXAxis",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(x: 10.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d{1.0, 0.0,
                                                                  0.0}},
            },
            {
                .test_name = "InXandYAxis",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  forces {
                    direction { axis: Y }
                    force: 20.0
                  }
                )pb"),
                .expected_stiffness = {0.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench =
                    ParseTextProtoOrDie(R"pb(x: 10.0 y: 20.0)pb"),
                .expected_force_directions =
                    {eigenmath::Vector3d{1.0, 0.0, 0.0},
                     eigenmath::Vector3d{0.0, 1.0, 0.0}},
            },
            {
                .test_name = "InXandYAxisWithCustomControllerParams",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  forces {
                    direction { axis: Y }
                    force: 20.0
                  }
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  translational_stiffness_orthogonal_to_direction: 123.0
                  rotational_stiffness_orthogonal_to_direction: 456.0
                )pb"),
                .expected_stiffness = {0.0, 0.0, 123.0, 456.0, 456.0, 456.0},
                .expected_wrench =
                    ParseTextProtoOrDie(R"pb(x: 10.0 y: 20.0)pb"),
                .expected_force_directions =
                    {eigenmath::Vector3d{1.0, 0.0, 0.0},
                     eigenmath::Vector3d{0.0, 1.0, 0.0}},
            },
            {
                .test_name = "InXandXYDirection",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  forces {
                    direction { vector { x: 1.0 y: 1.0 } }
                    force: 20.0
                  }
                )pb"),
                .expected_stiffness = {0.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(
                    R"pb(x: 24.142135623730951 y: 14.142135623730951)pb"),
                .expected_force_directions =
                    {eigenmath::Vector3d{1.0, 0.0, 0.0},
                     eigenmath::Vector3d{1.0 / M_SQRT2, 1.0 / M_SQRT2, 0.0}},
            },
            {
                .test_name = "InXWithZTorqueAxis",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  torques {
                    axis { axis: Z }
                    torque: 1.2
                  }
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 0.0},
                .expected_wrench =
                    ParseTextProtoOrDie(R"pb(x: 10.0 rz: 1.2)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitX()},
                .expected_torque_axes = {eigenmath::Vector3d::UnitZ()},
            },
            {
                .test_name = "InYWithYZTorqueAxis",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: Y }
                    force: 5.0
                  }
                  torques {
                    axis { axis: Y }
                    torque: 1.2
                  }
                  torques {
                    axis { axis: Z }
                    torque: 2.3
                  }
                )pb"),
                .expected_stiffness = {300.0, 0.0, 300.0, 300.0, 0.0, 0.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(y: 5.0
                                                            ry: 1.2
                                                            rz: 2.3)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitY()},
                .expected_torque_axes = {eigenmath::Vector3d::UnitY(),
                                         eigenmath::Vector3d::UnitZ()},
            },
            {
                .test_name = "InZWithZeroTorque",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: Z }
                    force: 10.0
                  }
                  torques {
                    axis { axis: Z }
                    torque: 0
                  }
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 300.0, 300.0, 0.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 10.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitZ()},
                .expected_torque_axes = {eigenmath::Vector3d::UnitZ()},
            },
            {
                .test_name = "InZWithNoCompliance",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: Z }
                    force: 10.0
                  }
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_translational_compliance {}
                  no_rotational_compliance {}
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 10.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitZ()},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{0.0, 0.0, 1.0, 0.0, 0.0, 0.0},
            },
            {
                .test_name = "InXYWithNoTranslationalCompliance",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  forces {
                    direction { axis: Y }
                    force: 20.0
                  }
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_translational_compliance {}
                )pb"),
                .expected_stiffness = {0.0, 0.0, 300.0, 300.0, 300.0, 300.0},
                .expected_wrench =
                    ParseTextProtoOrDie(R"pb(x: 10.0 y: 20.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitX(),
                                              eigenmath::Vector3d::UnitY()},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{1.0, 1.0, 0.0, 1.0, 1.0, 1.0},
            },
            {
                .test_name = "InXWithZTorqueWithNoRotationalCompliance",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: X }
                    force: 10.0
                  }
                  torques {
                    axis { axis: Z }
                    torque: 2.0
                  }
                )pb"),
                .controller_params = ParseTextProtoOrDie(R"pb(
                  no_rotational_compliance {}
                )pb"),
                .expected_stiffness = {0.0, 300.0, 300.0, 300.0, 300.0, 0.0},
                .expected_wrench =
                    ParseTextProtoOrDie(R"pb(x: 10.0 rz: 2.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitX()},
                .expected_torque_axes = {eigenmath::Vector3d::UnitZ()},
                .expected_wrench_selection_matrix_diagonal =
                    eigenmath::Vector6d{1.0, 1.0, 1.0, 0.0, 0.0, 1.0},
            },
            {
                .test_name = "ThreeForces",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: Y }
                    force: 5.0
                  }
                  forces {
                    direction { axis: Z }
                    force: 10.0
                  }
                  forces {
                    direction { axis: X }
                    force: 20.0
                  }
                )pb"),
                .expected_stiffness = {0.0, 0.0, 0.0, 300.0, 300.0, 300.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(y: 5.0
                                                            z: 10.0
                                                            x: 20.0)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitY(),
                                              eigenmath::Vector3d::UnitZ(),
                                              eigenmath::Vector3d::UnitX()},
            },
            {
                .test_name = "OneForceAndThreeTorques",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  forces {
                    direction { axis: Z }
                    force: 6.0
                  }
                  torques {
                    axis { axis: Z }
                    torque: 1.3
                  }
                  torques {
                    axis { axis: X }
                    torque: 2.1
                  }
                  torques {
                    axis { axis: Y }
                    torque: 1.8
                  }
                )pb"),
                .expected_stiffness = {300.0, 300.0, 0.0, 0.0, 0.0, 0.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(z: 6.0
                                                            rz: 1.3
                                                            rx: 2.1
                                                            ry: 1.8)pb"),
                .expected_force_directions = {eigenmath::Vector3d::UnitZ()},
                .expected_torque_axes = {eigenmath::Vector3d::UnitZ(),
                                         eigenmath::Vector3d::UnitX(),
                                         eigenmath::Vector3d::UnitY()},
            },
            {
                .test_name = "OnlyTorqueInZAxis",
                .apply_force = ParseTextProtoOrDie(R"pb(
                  torques {
                    axis { axis: Z }
                    torque: 1.5
                  }
                )pb"),
                .expected_stiffness = {300.0, 300.0, 300.0, 300.0, 300.0, 0.0},
                .expected_wrench = ParseTextProtoOrDie(R"pb(rz: 1.5)pb"),
                .expected_torque_axes = {eigenmath::Vector3d::UnitZ()},
            },
        }),
        Bool()),
    [](const TestParamInfo<std::tuple<ApplyForceTestParams, bool>>& info) {
      return std::get<ApplyForceTestParams>(info.param).test_name +
             (std::get<bool>(info.param) == true ? "_with_impedance_control"
                                                 : "_with_admittance_control");
    });

using ApplyForceErrorsTest =
    TestWithParam<std::tuple<ApplyForceTestParams, bool>>;

TEST_P(ApplyForceErrorsTest, ReturnsExpectedError) {
  const ApplyForceTestParams& test_case =
      std::get<ApplyForceTestParams>(GetParam());

  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_apply_force() =
      test_case.apply_force;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  EXPECT_THAT(BuildParams(params),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr(*test_case.expected_error_message)));
}

INSTANTIATE_TEST_SUITE_P(
    ApplyForceErrorsTests, ApplyForceErrorsTest,
    Combine(ValuesIn<ApplyForceTestParams>({
                {
                    .test_name = "no_forces_or_torques",
                    .apply_force = ParseTextProtoOrDie(R"pb()pb"),
                    .expected_error_message =
                        "ApplyForce must have at least one force or torque.",
                },
                {
                    .test_name = "too_many_forces",
                    .apply_force = ParseTextProtoOrDie(R"pb(
                      forces {
                        direction { axis: X }
                        force: 10.0
                      }
                      forces {
                        direction { axis: Y }
                        force: 10.0
                      }
                      forces {
                        direction { axis: Z }
                        force: 10.0
                      }
                      forces {
                        direction { vector { x: 10.0 z: 10.0 } }
                        force: 10.0
                      }
                    )pb"),
                    .expected_error_message =
                        "ApplyForce must have at most three forces.",
                },
                {
                    .test_name = "invalid_direction",
                    .apply_force = ParseTextProtoOrDie(R"pb(
                      forces {
                        direction {}
                        force: 10.0
                      }
                    )pb"),
                    .expected_error_message = "Invalid direction",
                },
                {
                    .test_name = "too_many_torques",
                    .apply_force = ParseTextProtoOrDie(R"pb(
                      torques {
                        axis { axis: X }
                        torque: 10.0
                      }
                      torques {
                        axis { axis: Y }
                        torque: 10.0
                      }
                      torques {
                        axis { axis: Z }
                        torque: 10.0
                      }
                      torques {
                        axis { vector { x: 10.0 z: 10.0 } }
                        torque: 10.0
                      }
                    )pb"),
                    .expected_error_message =
                        "ApplyForce must have at most three torques.",
                },
            }),
            Bool()),
    [](const TestParamInfo<std::tuple<ApplyForceTestParams, bool>>& info) {
      return std::get<ApplyForceTestParams>(info.param).test_name +
             (std::get<bool>(info.param) == true ? "_with_impedance_control"
                                                 : "_with_admittance_control");
    });

struct AlignRotationWithFrameTestParams {
  std::string test_name;
  // The AlignRotationWithFrame message to test.
  AlignRotationWithFrame align_rotation_with_frame;
  // A custom rotational stiffness to set.
  std::optional<eigenmath::Vector3d> rotational_stiffness;
  // The diagonal of the expected stiffness matrix.
  eigenmath::Vector6d expected_stiffness;
  // The expected wrench in the task frame.
  intrinsic_proto::icon::Wrench expected_wrench;
  // the expected task_t_tool_reference_pose.
  Pose3d expected_task_t_tool_reference_pose;
  // The expected error message. Only used in the errors test.
  std::optional<std::string> expected_error_message;
};

using AlignRotationWithFrameTest =
    TestWithParam<std::tuple<AlignRotationWithFrameTestParams, bool>>;

TEST_P(AlignRotationWithFrameTest, CreatesCorrectParameters) {
  const AlignRotationWithFrameTestParams& test_case =
      std::get<AlignRotationWithFrameTestParams>(GetParam());

  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_align_rotation_with_frame() =
      test_case.align_rotation_with_frame;
  AlignRotationWithFrame::ControllerParams& controller_params =
      *params.mutable_force_primitive()
           ->mutable_align_rotation_with_frame()
           ->mutable_controller_params();
  if (test_case.rotational_stiffness.has_value()) {
    controller_params.set_rotational_stiffness_rx(
        test_case.rotational_stiffness->x());
    controller_params.set_rotational_stiffness_ry(
        test_case.rotational_stiffness->y());
    controller_params.set_rotational_stiffness_rz(
        test_case.rotational_stiffness->z());
  }
  const bool use_impedance_control = std::get<bool>(GetParam());
  *params.mutable_force_control_settings() = MakeForceControlSettings(
      /*use_impedance_control=*/std::get<bool>(GetParam()));
  *params.mutable_task_params() = *params.mutable_task_params() =
      MakeDefaultTaskParams(
          /*include_joint_limits=*/false, /*include_cartesian_limits=*/false,
          use_impedance_control);
  ;

  ASSERT_OK_AND_ASSIGN(CartesianAdmittanceInfo::FixedParams fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.cartesian_target().tool_reference_wrench(),
              EqualsProto(test_case.expected_wrench));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_TRUE(actual_stiffness.isDiagonal());
  EXPECT_THAT(actual_stiffness.diagonal(),
              EigenMatrixNear(test_case.expected_stiffness, kDoubleEpsilon));

  // Check the C++ type because task_params and cartesian_target use two
  // different proto message types.
  ASSERT_OK_AND_ASSIGN(
      const Pose3d actual_task_t_tool_reference_pose,
      FromProto(
          impedance_params.cartesian_target().task_t_tool_reference_pose()));

  EXPECT_THAT(
      actual_task_t_tool_reference_pose,
      IsApprox(test_case.expected_task_t_tool_reference_pose, kDoubleEpsilon));
}

INSTANTIATE_TEST_SUITE_P(
    AlignRotationWithFrameTests, AlignRotationWithFrameTest,
    Combine(ValuesIn<AlignRotationWithFrameTestParams>({
                {
                    .test_name = "task_frame_is_reference_frame_no_force",
                    .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
                      reference_frame { task_frame {} }
                    )pb"),
                    .expected_stiffness = {0.0, 0.0, 0.0, 100.0, 100.0, 100.0},
                    .expected_wrench = ParseTextProtoOrDie(R"pb(x: 0.0
                                                                y: 0.0
                                                                z: 0.0)pb"),
                    .expected_task_t_tool_reference_pose = Pose3d::Identity(),
                },
                {
                    .test_name = "task_frame_is_reference_frame_with_z_force",
                    .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
                      reference_frame { task_frame {} }
                      force {
                        direction { axis: Z }
                        force: 10.0
                      }
                    )pb"),
                    .expected_stiffness = {0.0, 0.0, 0.0, 100.0, 100.0, 100.0},
                    .expected_wrench = ParseTextProtoOrDie(R"pb(x: 0.0
                                                                y: 0.0
                                                                z: 10.0)pb"),
                    .expected_task_t_tool_reference_pose = Pose3d::Identity(),
                },
                {
                    .test_name = "custom_reference_frame_with_z_force",
                    .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
                      reference_frame {
                        task_frame_t_reference_frame {
                          position { x: 0.1 y: 0.2 z: -0.3 }
                          orientation { x: 0.0 y: 0.0 z: 1.0 w: 0.0 }
                        }
                      }
                      force {
                        direction { axis: Z }
                        force: 10.0
                      }
                    )pb"),
                    .expected_stiffness = {0.0, 0.0, 0.0, 100.0, 100.0, 100.0},
                    .expected_wrench = ParseTextProtoOrDie(R"pb(x: 0.0
                                                                y: 0.0
                                                                z: 10.0)pb"),
                    .expected_task_t_tool_reference_pose =
                        Pose3d(eigenmath::Quaterniond(0.0, 0.0, 0.0, 1.0),
                               eigenmath::Vector3d(0.1, 0.2, -0.3)),
                },
                {
                    .test_name = "custom_stiffness",
                    .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
                      reference_frame { task_frame {} }
                    )pb"),
                    .rotational_stiffness = eigenmath::Vector3d{11.0, 22.0,
                                                                33.0},
                    .expected_stiffness = {0.0, 0.0, 0.0, 11.0, 22.0, 33.0},
                    .expected_wrench = ParseTextProtoOrDie(R"pb(x: 0.0
                                                                y: 0.0
                                                                z: 0.0)pb"),
                    .expected_task_t_tool_reference_pose = Pose3d::Identity(),
                },
            }),
            Bool()),
    [](const TestParamInfo<std::tuple<AlignRotationWithFrameTestParams, bool>>&
           info) {
      return std::get<AlignRotationWithFrameTestParams>(info.param).test_name +
             (std::get<bool>(info.param) == true ? "_with_impedance_control"
                                                 : "_with_admittance_control");
    });

using AlignRotationWithFrameErrorsTest =
    TestWithParam<AlignRotationWithFrameTestParams>;

TEST_P(AlignRotationWithFrameErrorsTest, ReturnsExpectedError) {
  const AlignRotationWithFrameTestParams& test_case = GetParam();

  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_align_rotation_with_frame() =
      test_case.align_rotation_with_frame;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  EXPECT_THAT(BuildParams(params),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr(*test_case.expected_error_message)));
}

INSTANTIATE_TEST_SUITE_P(
    AlignRotationWithFrameErrorsTests, AlignRotationWithFrameErrorsTest,
    ValuesIn<AlignRotationWithFrameTestParams>({
        {
            .test_name = "reference_frame_in_world",
            .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
              reference_frame { reference { id: "my_id_1234" } }
              force {
                direction { axis: Z }
                force: 10.0
              }
            )pb"),
            .expected_error_message =
                "AlignRotationWithFrame has a reference frame defined "
                "in the "
                "world, provide a reference pose instead.",
        },
        {
            .test_name = "no_reference_frame",
            .align_rotation_with_frame = ParseTextProtoOrDie(R"pb(
              force {
                direction { axis: Z }
                force: 10.0
              }
            )pb"),
            .expected_error_message = "AlignRotationWithFrame does not "
                                      "have a reference frame.",
        },
    }),
    [](const TestParamInfo<AlignRotationWithFrameErrorsTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(HoldTest, BuildsCorrectParameters) {
  ForcePrimitiveInfo::FixedParams params;
  *params.mutable_force_primitive()->mutable_hold() = Hold();
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.cartesian_target().tool_reference_wrench(),
              EqualsProto(intrinsic_proto::icon::Wrench()));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_TRUE(actual_stiffness.isDiagonal());
  EXPECT_THAT(
      actual_stiffness.diagonal(),
      EigenMatrixNear(eigenmath::Vector6d::Constant(300.0), kDoubleEpsilon));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_wrench_selection_matrix,
      FromProto(impedance_params.cartesian_target().wrench_selection_matrix()));
  EXPECT_THAT(actual_wrench_selection_matrix,
              IsApprox(eigenmath::Matrix6d::Identity()));
}

TEST(HoldTest, BuildsCorrectParametersWithNoTranslationalCompliance) {
  ForcePrimitiveInfo::FixedParams params;
  Hold* hold = params.mutable_force_primitive()->mutable_hold();
  hold->mutable_controller_params()->mutable_no_translational_compliance();
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();

  ASSERT_OK_AND_ASSIGN(const CartesianAdmittanceInfo::FixedParams& fixed_params,
                       BuildParams(params));
  const CartesianImpedanceParameters& impedance_params =
      fixed_params.cartesian_impedance_parameters();

  EXPECT_THAT(impedance_params.cartesian_target().tool_reference_wrench(),
              EqualsProto(intrinsic_proto::icon::Wrench()));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_stiffness,
      FromProto(impedance_params.cartesian_target().cartesian_stiffness()));
  EXPECT_TRUE(actual_stiffness.isDiagonal());
  EXPECT_THAT(
      actual_stiffness.diagonal(),
      EigenMatrixNear(eigenmath::Vector6d::Constant(300.0), kDoubleEpsilon));

  ASSERT_OK_AND_ASSIGN(
      const eigenmath::Matrix6d actual_wrench_selection_matrix,
      FromProto(impedance_params.cartesian_target().wrench_selection_matrix()));

  eigenmath::Matrix6d expected_wrench_selection_matrix =
      eigenmath::Matrix6d::Zero();
  expected_wrench_selection_matrix.block<3, 3>(3, 3) =
      eigenmath::Matrix3d::Identity();

  EXPECT_THAT(actual_wrench_selection_matrix,
              IsApprox(expected_wrench_selection_matrix));
}

}  // namespace
}  // namespace intrinsic::icon::force_primitive
