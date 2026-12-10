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
from google.protobuf import duration_pb2

from intrinsic.icon.actions import adio_utils

# isort: off

from intrinsic.icon.actions import cartesian_admittance_utils
from intrinsic.icon.actions import force_primitive_utils
from intrinsic.icon.actions import trajectory_admittance_utils

# isort: on
from intrinsic.icon.actions import point_to_point_move_utils
from intrinsic.icon.actions import stop_utils
from intrinsic.icon.actions import tare_force_torque_sensor_utils
from intrinsic.icon.actions import trajectory_tracking_action_utils
from intrinsic.icon.actions import wait_for_settling_utils

# isort: off

from intrinsic.icon.control.primitives.force_control.proto import force_primitives_pb2

# isort: on
from intrinsic.icon.proto import joint_space_pb2
from intrinsic.icon.python import create_action_utils

# isort: off

from intrinsic.manipulation.skills.force import contact_stiffness_pb2
from intrinsic.manipulation.skills.force import utils

# isort: on
import numpy as np

from intrinsic.math.python import data_types


FORCE_CONTROL_SETTINGS = utils.ForceControlParams(
    excessive_force_threshold=123.0,
    excessive_torque_threshold=456.0,
    virtual_translational_inertia=12.0,
    virtual_rotational_inertia=13.0,
    sensed_wrench_deadband=data_types.Wrench(
        force=[1.1, 1.2, 1.3], torque=[1.4, 1.5, 1.6]
    ),
)

DEFAULT_TASK_PARAMS = create_action_utils.build_task_params(
    robot_tip_t_robot_tool=data_types.Pose3(translation=[1.0, 2.0, 3.0]),
    robot_base_t_task=data_types.Pose3(translation=[4.0, 5.0, 6.0]),
    contact_stiffness=contact_stiffness_pb2.ContactStiffnessParams(
        default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
    ),
)



class ActionUtilsTest(absltest.TestCase):

  def test_create_trajectory_tracking_action(self):
    action = create_action_utils.create_trajectory_tracking_action(
        1,
        "my_part",
        joint_space_pb2.JointTrajectoryPVA(
            state=[
                joint_space_pb2.JointStatePVA(
                    position=[0.0, 0.0],
                    velocity=[0.0, 0.0],
                    acceleration=[0.0, 0.0],
                )
            ],
            time_since_start=[duration_pb2.Duration(seconds=2, nanos=14)],
        ),
    )

    self.assertEqual(
        action.proto.action_type_name,
        trajectory_tracking_action_utils.ACTION_TYPE_NAME,
    )

  def test_create_tare_force_torque_sensor_action(self):
    action = create_action_utils.create_tare_force_torque_sensor_action(
        2, "my_part"
    )

    self.assertEqual(
        action.proto.action_type_name,
        tare_force_torque_sensor_utils.ACTION_TYPE_NAME,
    )

  def test_create_point_to_point_move(self):
    action = create_action_utils.create_point_to_point_move_action(
        5, "my_part", [1.2, 2.3]
    )

    self.assertEqual(
        action.proto.action_type_name,
        point_to_point_move_utils.ACTION_TYPE_NAME,
    )

  def test_create_stop(self):
    action = create_action_utils.create_stop_action(4, "my_part")

    self.assertEqual(
        action.proto.action_type_name,
        stop_utils.ACTION_TYPE_NAME,
    )

  def test_create_wait_for_settling(self):
    action = create_action_utils.create_wait_for_settling_action(4, "my_part")

    self.assertEqual(
        action.proto.action_type_name,
        wait_for_settling_utils.ACTION_TYPE_NAME,
    )

  def test_create_adio(self):
    action = create_action_utils.create_digital_output_action(4, "my_part")

    self.assertEqual(
        action.proto.action_type_name,
        adio_utils.ACTION_TYPE_NAME,
    )



  def test_create_cartesian_admittance_action(self):
    action = create_action_utils.create_cartesian_admittance_action(
        6,
        "my_arm_part",
        "my_ftsensor_part",
        virtual_cartesian_inertia=np.diag([1.0, 2.0, 3.0, 4.0, 5.0, 6.0]),
        cartesian_stiffness=np.diag([1.0, 2.0, 3.0, 4.0, 5.0, 6.0]),
    )

    self.assertEqual(
        action.proto.action_type_name,
        cartesian_admittance_utils.ACTION_TYPE_NAME,
    )

  def test_create_approach_contact_action(self):
    action = create_action_utils.create_approach_contact_action(
        6,
        "my_arm_part",
        "my_ftsensor_part",
        virtual_cartesian_inertia=np.diag([1.0, 2.0, 3.0, 4.0, 5.0, 6.0]),
        contact_force=14.6,
        motion_direction_in_base=np.array([1.0, 0.0, 0.0]),
        mechanical_stiffness_at_contact=80000.0,
        tool_translational_stiffness_in_nullspace=300.0,
        tool_rotational_stiffness_in_nullspace=400.0,
    )

    self.assertEqual(
        action.proto.action_type_name,
        cartesian_admittance_utils.ACTION_TYPE_NAME,
    )

  def test_create_stabilize_contact_action(self):
    action = create_action_utils.create_stabilize_contact_action(
        6,
        "my_arm_part",
        "my_ftsensor_part",
        virtual_cartesian_inertia=np.diag([1.0, 2.0, 3.0, 4.0, 5.0, 6.0]),
        contact_force=14.6,
        motion_direction_in_base=np.array([1.0, 0.0, 0.0]),
        mechanical_stiffness_at_contact=80000.0,
        tool_translational_stiffness_in_nullspace=300.0,
        tool_rotational_stiffness_in_nullspace=400.0,
    )

    self.assertEqual(
        action.proto.action_type_name,
        cartesian_admittance_utils.ACTION_TYPE_NAME,
    )

  def test_create_trajectory_admittance_action(self):
    action = create_action_utils.create_pattern_search_action(
        6,
        "my_arm_part",
        "my_ftsensor_part",
        x_size_m=0.1,
        y_size_m=0.1,
        search_velocity_m_s=0.1,
        yaw_oscillation_amplitude_rad=0.1,
        yaw_oscillation_frequency_hz=1.0,
        search_force_newton=5.0,
        contact_stiffness=1e6,
        translational_virtual_inertia=5.0,
        rotational_virtual_inertia=5.0,
        robot_tip_t_robot_tool=data_types.Pose3(),
    )

    self.assertEqual(
        action.proto.action_type_name,
        trajectory_admittance_utils.ACTION_TYPE_NAME,
    )

  def test_create_make_contact_action(self):
    action = create_action_utils.create_make_contact_action(
        6,
        "my_arm_part",
        "my_ftsensor_part",
        primitive=force_primitives_pb2.MakeContact(),
        force_control_settings=FORCE_CONTROL_SETTINGS,
        task_params=DEFAULT_TASK_PARAMS,
    )

    self.assertEqual(
        action.proto.action_type_name,
        force_primitive_utils.ACTION_TYPE_NAME,
    )




if __name__ == "__main__":
  absltest.main()
