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

"""Helper module to construct a TrajectoryAdmittance action."""

import dataclasses

from intrinsic.icon.actions import cartesian_impedance_pb2
from intrinsic.icon.actions import impedance_trajectory_generators_pb2
from intrinsic.icon.actions import trajectory_admittance_action_pb2
from intrinsic.icon.proto import cart_space_pb2
from intrinsic.icon.python import actions
from intrinsic.kinematics.types import joint_limits_pb2
from intrinsic.math.python import data_types

ACTION_TYPE_NAME = "intrinsic.trajectory_admittance_action"


@dataclasses.dataclass(frozen=True)
class StateVariables:
  SENSED_FORCE = "intrinsic.sensed_force"
  SETTLED_FOR_SECONDS = "intrinsic.settled_for_seconds"
  IS_SETTLED = "intrinsic.is_settled"
  ELAPSED_TIME_SECONDS = "elapsed_time_seconds"
  DISTANCE_TRAVELED = "intrinsic.translational_distance_traveled"
  MAX_DISPLACEMENT_IN_WINDOW = (
      "maximum_translational_displacement_in_time_window"
  )


def create_pattern_search_action(
    action_id: int,
    joint_position_part_name: str,
    ft_sensor_part_name: str,
    *,
    x_size_m: float,
    y_size_m: float,
    search_velocity_m_s: float,
    yaw_oscillation_amplitude_rad: float,
    yaw_oscillation_frequency_hz: float,
    search_force_newton: float,
    contact_stiffness: float,
    translational_virtual_inertia: float,
    rotational_virtual_inertia: float,
    robot_tip_t_robot_tool: data_types.Pose3,
    joint_limits: joint_limits_pb2.JointLimits | None = None,
    cartesian_limits: cart_space_pb2.CartesianLimits | None = None,
    sensed_wrench_deadband: data_types.Wrench | None = None,
    state_variable_config: (
        cartesian_impedance_pb2.StateVariableConfiguration | None
    ) = None,
    translational_virtual_stiffness_x_y: float | None = None,
) -> actions.Action:
  """Creates a TrajectoryAdmittance action configured for pattern search.

  This function only sets the most relevant parameters of the action. To set
  advanced parameters directly manipulate the returned action.proto.

  Args:
    action_id: The ID of the action.
    joint_position_part_name:  The name of the part providing the JointPosition
      interface.
    ft_sensor_part_name: The name of the part providing the ForceTorqueSensor
      interface,
    x_size_m: Width of search rectangle in the robot tip x-direction.
    y_size_m: Width of search rectangle in the robot tip y-direction.
    search_velocity_m_s: Maximum translational velocity during search in meter
      per second.
    yaw_oscillation_amplitude_rad: Amplitude of rotational oscillation around
      search z axis.
    yaw_oscillation_frequency_hz: Frequency of rotational oscillation around
      search z axis.
    search_force_newton: Feedforward force (in N) to exert normal to the task
      plane, which is aligned with the z-axis of the task frame.
    contact_stiffness: Combined stiffness of arm and environment during contact.
      Used to compute an overdamping coefficient for stable contact. Unit is
      N/m. Guideline is to use 5000 for suction grippers, 60000 for cobots and
      100000 for stiffly mounted industrial robots.
    translational_virtual_inertia: Desired virtual task-space inertia in
      translation in kg * m^2.
    rotational_virtual_inertia: Desired virtual task-space inertia in rotation
      kg * m^2.
    robot_tip_t_robot_tool: Transform from the robot's flange to a tool frame
      where motions and forces are being commanded.
    joint_limits: The joint limits to apply to the motion.
    cartesian_limits: Cartesian limits for the motion. Action will fail if a
      motion target violates Cartesian limits.
    sensed_wrench_deadband: Deadband to be applied to the sensed wrench. Any
      wrench readings whose absolute value is smaller than this are treated as
      zero. Applied for every axis independently.
    state_variable_config: The configuration of the actions state variables. If
      no proto is provided the configuration is set to the default values. Look
      at the proto for more information on this.
    translational_virtual_stiffness_x_y: Virtual translational stiffness of
      end-effector in the 2d search plane in N/m, in x-y direction of the task
      frame. Defaults to zero.

  Returns:
    The TrajectoryAdmittance action.
  """
  params = trajectory_admittance_action_pb2.TrajectoryAdmittanceActionFixedParams(
      lissajous_search_pattern=impedance_trajectory_generators_pb2.LissajousImpedanceSearchPattern(
          search_pattern_2d=impedance_trajectory_generators_pb2.LissajousSearchPattern2D(
              x_size=x_size_m, y_size=y_size_m, max_velocity=search_velocity_m_s
          ),
          yaw_oscillation_amplitude_rad=yaw_oscillation_amplitude_rad,
          yaw_oscillation_frequency_hz=yaw_oscillation_frequency_hz,
          search_force_newton=search_force_newton,
          contact_stiffness=contact_stiffness,
          translational_virtual_inertia=translational_virtual_inertia,
          rotational_virtual_inertia=rotational_virtual_inertia,
          robot_tip_t_robot_tool=data_types.pose3_to_transform(
              robot_tip_t_robot_tool
          ),
      ),
  )
  if joint_limits is not None:
    params.constraints.joint_limits.CopyFrom(joint_limits)

  if cartesian_limits is not None:
    params.constraints.cartesian_limits.CopyFrom(cartesian_limits)

  if sensed_wrench_deadband is not None:
    params.algorithm_configuration.sensed_wrench_deadband.CopyFrom(
        data_types.wrench_to_proto(sensed_wrench_deadband)
    )

  if state_variable_config is not None:
    params.state_variable_configuration.CopyFrom(state_variable_config)

  if translational_virtual_stiffness_x_y is not None:
    params.lissajous_search_pattern.translational_virtual_stiffness_x_y = (
        translational_virtual_stiffness_x_y
    )

  return actions.Action(
      action_id,
      ACTION_TYPE_NAME,
      {"arm": joint_position_part_name, "ft_sensor": ft_sensor_part_name},
      params=params,
  )
