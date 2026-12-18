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

#include "intrinsic/icon/control/primitives/force_control/trajectory_action_builder.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/icon/actions/cartesian_impedance.pb.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_trajectory_primitive_info.h"
#include "intrinsic/icon/actions/impedance_trajectory_generators.pb.h"
#include "intrinsic/icon/actions/trajectory_admittance_info.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/proto/cart_space.pb.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/kinematics/types/joint_limits.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "protobuf-matchers/protocol-buffer-matchers.h"

namespace intrinsic::icon {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic::eigenmath::testing::IsApprox;
using ::intrinsic_proto::force::Push;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::intrinsic_proto::icon::actions::proto::LissajousImpedanceSearchPattern;
using ::intrinsic_proto::icon::actions::proto::TaskParams;
using ::protobuf_matchers::EqualsProto;
using ::protobuf_matchers::proto::Partially;
using ::testing::HasSubstr;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::ValuesIn;

ForceControlSettings MakeForceControlSettings() {
  return ParseTextProtoOrDie(R"pb(
    excessive_force_threshold: 50.0
    excessive_torque_threshold: 20.0
    virtual_translational_inertia: 10.0
    virtual_rotational_inertia: 5.0
    sensed_wrench_deadband { x: 2.0 y: 2.0 z: 1.0 rx: 0.5 ry: 0.5 rz: 0.5 }
  )pb");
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

TaskParams MakeDefaultTaskParams(bool include_joint_limits = false,
                                 bool include_cartesian_limits = false) {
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
  return params;
}

TEST(BuilderTest, FailsForUnsupportedPrimitive) {
  ForceTrajectoryPrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();
  *params.mutable_force_primitive()->mutable_make_contact() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        max_contact_force: 10.0
      )pb");
  EXPECT_THAT(
      BuildTrajectoryAdmittanceParams(params),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr(
              "Force primitive is not supported for trajectory admittance.")));
}

struct PushTestParams {
  std::string test_name;
  Push push;
  LissajousImpedanceSearchPattern expected_search_pattern;
};

using PushTest = TestWithParam<PushTestParams>;

TEST_P(PushTest, ReturnsExpectedParams) {
  const PushTestParams& test_params = GetParam();

  ForceTrajectoryPrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() = MakeDefaultTaskParams();
  *params.mutable_force_trajectory_primitive()->mutable_push() =
      test_params.push;

  ASSERT_OK_AND_ASSIGN(const TrajectoryAdmittanceInfo::FixedParams fixed_params,
                       BuildTrajectoryAdmittanceParams(params));

  const intrinsic_proto::icon::Wrench& sensed_wrench_deadband =
      fixed_params.algorithm_configuration().sensed_wrench_deadband();

  EXPECT_EQ(sensed_wrench_deadband.x(), 2.0);
  EXPECT_EQ(sensed_wrench_deadband.y(), 2.0);
  EXPECT_EQ(sensed_wrench_deadband.z(), 1.0);
  EXPECT_EQ(sensed_wrench_deadband.rx(), 0.5);
  EXPECT_EQ(sensed_wrench_deadband.ry(), 0.5);
  EXPECT_EQ(sensed_wrench_deadband.rz(), 0.5);

  const LissajousImpedanceSearchPattern& search_pattern =
      fixed_params.lissajous_search_pattern();

  ASSERT_OK_AND_ASSIGN(const Pose3d actual_robot_base_t_task,
                       FromProto(search_pattern.base_t_task()));
  ASSERT_OK_AND_ASSIGN(Pose3d expected_robot_base_t_task,
                       FromProto(params.task_params().robot_base_t_task()));
  EXPECT_THAT(actual_robot_base_t_task, IsApprox(expected_robot_base_t_task));

  ASSERT_OK_AND_ASSIGN(const Pose3d actual_robot_tip_t_robot_tool,
                       FromProto(search_pattern.robot_tip_t_robot_tool()));
  ASSERT_OK_AND_ASSIGN(
      Pose3d expected_robot_tip_t_robot_tool,
      FromProto(params.task_params().robot_tip_t_robot_tool()));
  EXPECT_THAT(actual_robot_tip_t_robot_tool,
              IsApprox(expected_robot_tip_t_robot_tool));

  EXPECT_EQ(search_pattern.search_force_newton(),
            test_params.push.push_force());

  // Overwrite the expected parameters which are the same for all tests.
  LissajousImpedanceSearchPattern expected_search_pattern =
      test_params.expected_search_pattern;
  expected_search_pattern.set_contact_stiffness(10000.0);
  expected_search_pattern.set_rotational_virtual_stiffness_roll_pitch(100.0);
  expected_search_pattern.set_translational_virtual_inertia(10.0);
  expected_search_pattern.set_rotational_virtual_inertia(5.0);

  EXPECT_THAT(search_pattern, Partially(EqualsProto(expected_search_pattern)));

  EXPECT_FALSE(fixed_params.constraints().has_joint_limits());
  EXPECT_FALSE(fixed_params.constraints().has_cartesian_limits());
}

INSTANTIATE_TEST_SUITE_P(
    PushTests, PushTest,
    ValuesIn<PushTestParams>({
        {
            .test_name = "default_config_in_z_axis",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 10.0
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 1.0e-6
                y_size: 1.0e-6
                max_velocity: 0.01
              }
              search_force_newton: 10.0
              yaw_oscillation_amplitude_rad: 0.0
              yaw_oscillation_frequency_hz: 0.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "default_rotational_oscillation",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 50.0
              rotational_oscillation {}
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 1.0e-6
                y_size: 1.0e-6
                max_velocity: 0.01
              }
              search_force_newton: 50.0
              yaw_oscillation_amplitude_rad: 0.17
              yaw_oscillation_frequency_hz: 1.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "custom_rotational_oscillation",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 50.0
              rotational_oscillation { frequency: 2.0 amplitude: 0.5 }
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 1.0e-6
                y_size: 1.0e-6
                max_velocity: 0.01
              }
              search_force_newton: 50.0
              yaw_oscillation_amplitude_rad: 0.5
              yaw_oscillation_frequency_hz: 2.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "default_translational_oscillation",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 15.0
              translational_oscillation {}
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 0.0005
                y_size: 0.0005
                max_velocity: 0.01
              }
              search_force_newton: 15.0
              yaw_oscillation_amplitude_rad: 0.0
              yaw_oscillation_frequency_hz: 0.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "custom_translational_oscillation",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 13.0
              translational_oscillation {
                amplitude: 0.01
                motion_velocity: 0.003
              }
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 0.01
                y_size: 0.01
                max_velocity: 0.003
              }
              search_force_newton: 13.0
              yaw_oscillation_amplitude_rad: 0.0
              yaw_oscillation_frequency_hz: 0.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "custom_rotational_and_translational_oscillation",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 13.0
              translational_oscillation {
                amplitude: 0.01
                motion_velocity: 0.003
              }
              rotational_oscillation { frequency: 2.0 amplitude: 0.5 }
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 0.01
                y_size: 0.01
                max_velocity: 0.003
              }
              search_force_newton: 13.0
              yaw_oscillation_amplitude_rad: 0.5
              yaw_oscillation_frequency_hz: 2.0
              translational_virtual_stiffness_x_y: 10.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
        {
            .test_name = "custom_translational_stiffness",
            .push = ParseTextProtoOrDie(R"pb(
              motion_direction { axis: Z }
              push_force: 10.0
              controller_params { translational_stiffness: 123.0 }
            )pb"),
            .expected_search_pattern = ParseTextProtoOrDie(R"pb(
              search_pattern_2d {
                x_size: 1.0e-6
                y_size: 1.0e-6
                max_velocity: 0.01
              }
              search_force_newton: 10.0
              yaw_oscillation_amplitude_rad: 0.0
              yaw_oscillation_frequency_hz: 0.0
              translational_virtual_stiffness_x_y: 123.0
              rotational_virtual_stiffness_yaw: 2.0
            )pb"),
        },
    }),
    [](const TestParamInfo<PushTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(BuilderTest, WithJointLimits) {
  ForceTrajectoryPrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() =
      MakeDefaultTaskParams(/*include_joint_limits=*/true);
  *params.mutable_force_trajectory_primitive()->mutable_push() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        push_force: 10.0
      )pb");

  ASSERT_OK_AND_ASSIGN(const TrajectoryAdmittanceInfo::FixedParams fixed_params,
                       BuildTrajectoryAdmittanceParams(params));

  EXPECT_THAT(fixed_params.constraints().joint_limits(),
              EqualsProto(MakeDefaultJointLimits()));
}

TEST(BuilderTest, WithCartesianLimits) {
  ForceTrajectoryPrimitiveInfo::FixedParams params;
  *params.mutable_force_control_settings() = MakeForceControlSettings();
  *params.mutable_task_params() =
      MakeDefaultTaskParams(/*include_joint_limits=*/false,
                            /*include_cartesian_limits=*/true);
  *params.mutable_force_trajectory_primitive()->mutable_push() =
      ParseTextProtoOrDie(R"pb(
        motion_direction { axis: Z }
        push_force: 10.0
      )pb");

  ASSERT_OK_AND_ASSIGN(const TrajectoryAdmittanceInfo::FixedParams fixed_params,
                       BuildTrajectoryAdmittanceParams(params));

  EXPECT_THAT(fixed_params.constraints().cartesian_limits(),
              EqualsProto(MakeDefaultCartesianLimits()));
}

}  // namespace
}  // namespace intrinsic::icon
