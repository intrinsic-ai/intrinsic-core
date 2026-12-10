# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

from absl.testing import absltest
from absl.testing import parameterized

from intrinsic.icon.actions import cartesian_impedance_pb2
from intrinsic.icon.actions import trajectory_admittance_action_pb2
from intrinsic.icon.actions import trajectory_admittance_utils
from intrinsic.icon.proto import cart_space_pb2
from intrinsic.kinematics.types import joint_limits_pb2
from intrinsic.math.python import data_types
from intrinsic.solutions.testing import compare

StateVariables = trajectory_admittance_utils.StateVariables


class TrajectoryAmittanceUtilsTest(parameterized.TestCase):

  def test_create_pattern_search_action(self):
    want_joint_limits = joint_limits_pb2.JointLimits(
        min_position=joint_limits_pb2.RepeatedDouble(
            values=[-8.0, -8.1, -8.2, -8.3, -8.4, -8.5]
        ),
        max_position=joint_limits_pb2.RepeatedDouble(
            values=[8.0, 8.1, 8.2, 8.3, 8.4, 8.5]
        ),
    )
    want_cartesian_limits = cart_space_pb2.CartesianLimits(
        min_translational_position=[-9.0, -9.1, -9.2],
        max_translational_position=[9.0, 9.1, 92.0],
    )
    want_sensed_wrench_deadband = data_types.Wrench(
        force=[10.0, 10.1, 10.2], torque=[10.3, 10.4, 10.5]
    )
    want_state_variable_config = (
        cartesian_impedance_pb2.StateVariableConfiguration(
            translation_velocity_error_threshold=1e-2
        )
    )

    action = trajectory_admittance_utils.create_pattern_search_action(
        84,
        "arm_part",
        "ft_sensor_part",
        x_size_m=0.11,
        y_size_m=0.12,
        search_velocity_m_s=0.13,
        yaw_oscillation_amplitude_rad=0.14,
        yaw_oscillation_frequency_hz=1.1,
        search_force_newton=5.0,
        contact_stiffness=5.0e5,
        translational_virtual_inertia=3.0,
        rotational_virtual_inertia=3.0,
        robot_tip_t_robot_tool=data_types.Pose3(translation=[2.1, 2.2, 2.3]),
        joint_limits=want_joint_limits,
        cartesian_limits=want_cartesian_limits,
        sensed_wrench_deadband=want_sensed_wrench_deadband,
        state_variable_config=want_state_variable_config,
        translational_virtual_stiffness_x_y=4.5,
    )

    self.assertEqual(action.id, 84)
    self.assertEqual(
        action.proto.slot_part_map.slot_name_to_part_name["arm"], "arm_part"
    )
    self.assertEqual(
        action.proto.slot_part_map.slot_name_to_part_name["ft_sensor"],
        "ft_sensor_part",
    )
    self.assertEqual(
        action.proto.action_type_name, "intrinsic.trajectory_admittance_action"
    )

    got_params = (
        trajectory_admittance_action_pb2.TrajectoryAdmittanceActionFixedParams()
    )
    self.assertTrue(action.proto.fixed_parameters.Unpack(got_params))

    search_pattern = got_params.lissajous_search_pattern

    self.assertEqual(search_pattern.search_pattern_2d.x_size, 0.11)
    self.assertEqual(search_pattern.search_pattern_2d.y_size, 0.12)
    self.assertEqual(search_pattern.search_pattern_2d.max_velocity, 0.13)
    self.assertEqual(search_pattern.yaw_oscillation_amplitude_rad, 0.14)
    self.assertEqual(search_pattern.yaw_oscillation_frequency_hz, 1.1)
    self.assertEqual(search_pattern.search_force_newton, 5.0)
    self.assertEqual(search_pattern.contact_stiffness, 5.0e5)
    self.assertEqual(search_pattern.translational_virtual_inertia, 3.0)
    self.assertEqual(search_pattern.rotational_virtual_inertia, 3.0)
    self.assertEqual(search_pattern.robot_tip_t_robot_tool.pos.x, 2.1)
    self.assertEqual(search_pattern.robot_tip_t_robot_tool.pos.y, 2.2)
    self.assertEqual(search_pattern.robot_tip_t_robot_tool.pos.z, 2.3)
    self.assertEqual(search_pattern.robot_tip_t_robot_tool.rot.qw, 1.0)
    self.assertEqual(search_pattern.translational_virtual_stiffness_x_y, 4.5)

    compare.assertProto2Equal(
        self, got_params.constraints.joint_limits, want_joint_limits
    )
    compare.assertProto2Equal(
        self, got_params.constraints.cartesian_limits, want_cartesian_limits
    )
    compare.assertProto2Equal(
        self,
        got_params.algorithm_configuration.sensed_wrench_deadband,
        data_types.wrench_to_proto(want_sensed_wrench_deadband),
    )
    compare.assertProto2Equal(
        self,
        got_params.state_variable_configuration,
        want_state_variable_config,
    )

  @parameterized.named_parameters([
      dict(
          testcase_name="sensed_force",
          state_variable=StateVariables.SENSED_FORCE,
          expected_value="intrinsic.sensed_force",
      ),
      dict(
          testcase_name="settled_for_seconds",
          state_variable=StateVariables.SETTLED_FOR_SECONDS,
          expected_value="intrinsic.settled_for_seconds",
      ),
      dict(
          testcase_name="is_settled",
          state_variable=StateVariables.IS_SETTLED,
          expected_value="intrinsic.is_settled",
      ),
      dict(
          testcase_name="elapsed_time_seconds",
          state_variable=StateVariables.ELAPSED_TIME_SECONDS,
          expected_value="elapsed_time_seconds",
      ),
      dict(
          testcase_name="translational_distance_traveled",
          state_variable=StateVariables.DISTANCE_TRAVELED,
          expected_value="intrinsic.translational_distance_traveled",
      ),
      dict(
          testcase_name="maximum_translational_displacement",
          state_variable=StateVariables.MAX_DISPLACEMENT_IN_WINDOW,
          expected_value="maximum_translational_displacement_in_time_window",
      ),
  ])
  def test_statevariables(
      self,
      state_variable: StateVariables,
      expected_value: str,
  ):
    self.assertEqual(state_variable, expected_value)


if __name__ == "__main__":
  absltest.main()
