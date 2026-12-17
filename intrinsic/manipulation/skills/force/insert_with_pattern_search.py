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

"""Skill that runs pattern search for insertion."""

import datetime
import enum
import logging
import operator

import numpy as np

from intrinsic.assets import id_utils
from intrinsic.icon.actions import cartesian_admittance_utils
from intrinsic.icon.actions import cartesian_impedance_pb2
from intrinsic.icon.actions import stop_utils
from intrinsic.icon.actions import trajectory_admittance_utils
from intrinsic.icon.equipment import resolved_dependency_utils
from intrinsic.icon.python import cancelation
from intrinsic.icon.python import create_action_utils
from intrinsic.icon.python import icon_api
from intrinsic.manipulation.skills.force import contact_stiffness_params
from intrinsic.manipulation.skills.force import insert_with_pattern_search_pb2
from intrinsic.manipulation.skills.force import utils
from intrinsic.math.proto import vector3_pb2
from intrinsic.skills.proto import footprint_pb2
from intrinsic.skills.python import skill_interface
from intrinsic.util import decorators

SWITCHING_FORCE_RATIO = 0.8


class ActionId(enum.IntEnum):
  TARE = 0
  APPROACH = 1
  STOP = 3
  SEARCH = 4
  PUSH = 5


# The stifness range needs to be limited to avoid numerical problems.
MIN_STIFFNESS = 1.0e-3
MAX_STIFFNESS = 1.0e7

# The minimal approach time ensures that short force spikes when starting the
# motion do not trigger the reaction. This happens sometimes in simulation and
# makes the skill flaky.
MIN_APPROACH_TIME_S = 0.05

# The minimal timeout has to be bigger as the MIN_APPROACH_TIME_S to avoid
# confusing race conditions between the action transitions.
MIN_TIMEOUT_S = 2.0 * MIN_APPROACH_TIME_S
# The timeout has a maximum of 600 s to avoid problems with the overall skill
# runtime.
MAX_TIMEOUT_S = 600.0

# The peg displacement has to be between 0.01 mm and 1.0 m to avoid numerical
# problems.
MIN_DISPLACEMENT_M = 1e-5
MAX_DISPLACEMENT_M = 1.0

# The maximal translational search velocity has to be between 1e-10 m/s and
# 0.2 m/s.
MIN_SEARCH_VELOCITY_M_S = 1e-4
MAX_SEARCH_VELOCITY_M_S = 0.2

# The latch detection duration has to be between 1 ms and 60 s.
MIN_LATCH_DETECTION_DURATION_S = 1e-3
MAX_LATCH_DETECTION_DURATION_S = 60.0

# The yaw oscillation frequenzy has to between 0 (no oscillation) and 10 Hz.
MIN_YAW_OSCILLATION_FREQUENCY_HZ = 0.0
MAX_YAW_OSCILLATION_FREQUENCY_HZ = 10.0

# The yaw oscillation amplitude has to be between 0 (no oscillation) and Pi/2.
MIN_YAW_OSCILLATION_AMPLITUDE_RAD = 0.0
MAX_YAW_OSCILLATION_AMPLITUDE_RAD = 1.571

MIN_PATTERN_SIZE_M = 0.0
MAX_PATTERN_SIZE_M = 1.0


def _has_arm_part(
    params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
) -> bool:
  """Returns whether `params.arm_part` refers to an object.

  Like `IconResolvedDependency.get_position_part_and_kinematic_object`, treats
  an empty reference as unset.
  """
  return bool(params.arm_part.id or params.arm_part.by_name.object_name)


class InsertWithPatternSearch(skill_interface.Skill):
  """Skill that runs pattern search for insertion."""

  @decorators.overrides(skill_interface.Skill)
  def get_footprint(
      self,
      request: skill_interface.GetFootprintRequest[
          insert_with_pattern_search_pb2.InsertWithPatternSearchParams
      ],
      context: skill_interface.GetFootprintContext,
  ) -> footprint_pb2.Footprint:
    params = request.params
    if _has_arm_part(params):
      # Avoid connecting to ICON if `arm_part` already refers to the robot's
      # object, so that footprinting also works if ICON is not running. Unlike
      # `execute`, this does not check that `arm_part` is an arm part of
      # `params.robot`.
      kinematic_object = context.object_world.get_kinematic_object(
          params.arm_part
      )
    else:
      icon_resolved_dependency = (
          resolved_dependency_utils.connect_to_icon_resolved_dependency(
              params.robot
          )
      )
      kinematic_object = (
          icon_resolved_dependency.get_position_part_and_kinematic_object(
              context.object_world
          ).kinematic_object
      )

    return footprint_pb2.Footprint(
        object_reservation=[
            footprint_pb2.ObjectWorldReservation(
                type=footprint_pb2.ObjectWorldReservation.WRITE,
                object=kinematic_object.reference.by_name,
            ),
        ],
    )

  def validate_parameters(
      self,
      params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      min_force: float,
      max_force: float,
  ) -> None:
    # TODO(b/315270486): Update the proto with the new limits.

    def check_in_limits(field: str, *, min_value: float, max_value: float):
      retriever = operator.attrgetter(field)
      value = retriever(params)
      if value < min_value or value > max_value:
        raise ValueError(
            f"{field} is {value}, but must be between {min_value} and"
            f" {max_value}."
        )

    if params.peg.WhichOneof("transform_node_reference") is None:
      raise ValueError("peg must be set.")

    check_in_limits(
        "contact_hole_plane.contact_force",
        min_value=min_force,
        max_value=max_force,
    )
    check_in_limits(
        "contact_hole_plane.timeout_sec",
        min_value=MIN_TIMEOUT_S,
        max_value=MAX_TIMEOUT_S,
    )
    check_in_limits(
        "contact_hole_plane.peg_translational_stiffness_in_nullspace",
        min_value=MIN_STIFFNESS,
        max_value=MAX_STIFFNESS,
    )
    check_in_limits(
        "contact_hole_plane.peg_rotational_stiffness_in_nullspace",
        min_value=MIN_STIFFNESS,
        max_value=MAX_STIFFNESS,
    )
    check_in_limits(
        "search_for_hole.contact_force",
        min_value=min_force,
        max_value=max_force,
    )
    check_in_limits(
        "search_for_hole.contact_force",
        min_value=min_force,
        max_value=max_force,
    )
    check_in_limits(
        "search_for_hole.peg_rotational_stiffness_in_nullspace",
        min_value=MIN_STIFFNESS,
        max_value=MAX_STIFFNESS,
    )
    check_in_limits(
        "search_for_hole.peg_yaw_oscillation_frequency",
        min_value=MIN_YAW_OSCILLATION_FREQUENCY_HZ,
        max_value=MAX_YAW_OSCILLATION_FREQUENCY_HZ,
    )
    check_in_limits(
        "search_for_hole.peg_yaw_oscillation_amplitude",
        min_value=MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
        max_value=MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
    )
    check_in_limits(
        "search_for_hole.peg_z_displacement",
        min_value=MIN_DISPLACEMENT_M,
        max_value=MAX_DISPLACEMENT_M,
    )
    check_in_limits(
        "search_for_hole.timeout_sec",
        min_value=MIN_TIMEOUT_S,
        max_value=MAX_TIMEOUT_S,
    )
    check_in_limits(
        "search_for_hole.translational_virtual_stiffness_x_y",
        min_value=MIN_STIFFNESS,
        max_value=MAX_STIFFNESS,
    )
    check_in_limits(
        "search_for_hole.lissajous_params.x_size",
        min_value=MIN_PATTERN_SIZE_M,
        max_value=MAX_PATTERN_SIZE_M,
    )
    check_in_limits(
        "search_for_hole.lissajous_params.y_size",
        min_value=MIN_PATTERN_SIZE_M,
        max_value=MAX_PATTERN_SIZE_M,
    )
    check_in_limits(
        "search_for_hole.lissajous_params.max_velocity",
        min_value=MIN_SEARCH_VELOCITY_M_S,
        max_value=MAX_SEARCH_VELOCITY_M_S,
    )
    check_in_limits(
        "search_for_hole.latch_detection.bounded_displacement",
        min_value=MIN_DISPLACEMENT_M,
        max_value=MAX_DISPLACEMENT_M,
    )
    check_in_limits(
        "search_for_hole.latch_detection.duration_sec",
        min_value=MIN_LATCH_DETECTION_DURATION_S,
        max_value=MAX_LATCH_DETECTION_DURATION_S,
    )

    check_in_limits(
        "push_peg.push_force", min_value=min_force, max_value=max_force
    )
    check_in_limits(
        "push_peg.peg_z_displacement",
        min_value=MIN_DISPLACEMENT_M,
        max_value=MAX_DISPLACEMENT_M,
    )
    check_in_limits(
        "push_peg.timeout_sec",
        min_value=MIN_TIMEOUT_S,
        max_value=MAX_TIMEOUT_S,
    )
    check_in_limits(
        "push_peg.peg_yaw_oscillation_frequency",
        min_value=MIN_YAW_OSCILLATION_FREQUENCY_HZ,
        max_value=MAX_YAW_OSCILLATION_FREQUENCY_HZ,
    )
    check_in_limits(
        "push_peg.peg_yaw_oscillation_amplitude",
        min_value=MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
        max_value=MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
    )
    check_in_limits(
        "push_peg.lissajous_params.x_size",
        min_value=MIN_PATTERN_SIZE_M,
        max_value=MAX_PATTERN_SIZE_M,
    )
    check_in_limits(
        "push_peg.lissajous_params.y_size",
        min_value=MIN_PATTERN_SIZE_M,
        max_value=MAX_PATTERN_SIZE_M,
    )
    check_in_limits(
        "push_peg.lissajous_params.max_velocity",
        min_value=MIN_SEARCH_VELOCITY_M_S,
        max_value=MAX_SEARCH_VELOCITY_M_S,
    )
    check_in_limits(
        "push_peg.latch_detection.bounded_displacement",
        min_value=MIN_DISPLACEMENT_M,
        max_value=MAX_DISPLACEMENT_M,
    )
    check_in_limits(
        "push_peg.latch_detection.duration_sec",
        min_value=MIN_LATCH_DETECTION_DURATION_S,
        max_value=MAX_LATCH_DETECTION_DURATION_S,
    )

    contact_stiffness_params.from_params(
        params.contact_stiffness, MIN_STIFFNESS, MAX_STIFFNESS
    )

  @decorators.overrides(skill_interface.Skill)
  def execute(
      self,
      request: skill_interface.ExecuteRequest[
          insert_with_pattern_search_pb2.InsertWithPatternSearchParams
      ],
      context: skill_interface.ExecuteContext,
  ) -> None:
    logging.info("Executing InsertWithPatternSearch skill version 2.")
    params = request.params

    if params.peg.WhichOneof("transform_node_reference") is None:
      raise ValueError("peg must be set.")

    if not params.HasField("hole"):
      params.hole.CopyFrom(params.peg)

    icon_resolved_dependency = (
        resolved_dependency_utils.connect_to_icon_resolved_dependency(
            params.robot
        )
    )
    world = context.object_world
    part_with_object = (
        icon_resolved_dependency.get_position_part_and_kinematic_object(
            world, params.arm_part if params.HasField("arm_part") else None
        )
    )
    position_part_name = part_with_object.part_name
    robot_node = part_with_object.kinematic_object
    # Use an explicitly given force-torque sensor part as is. Otherwise, fall
    # back to the single `HalForceTorqueSensorPart` of the ICON instance.
    ft_part_name = params.force_torque_sensor_part
    if not ft_part_name:
      ft_part_name = (
          icon_resolved_dependency.get_force_torque_sensor_part_name()
      )
    logging.info(
        "Executing on ICON arm part '%s' and force-torque sensor part '%s'.",
        position_part_name,
        ft_part_name,
    )
    force_control_params = utils.ForceControlParams.from_proto(
        icon_resolved_dependency.get_force_control_settings(ft_part_name)
    )

    peg_node = world.get_transform_node(params.peg)
    hole_node = world.get_transform_node(params.hole)

    base_t_hole = world.get_transform(node_a=robot_node, node_b=hole_node)
    motion_direction_in_base = base_t_hole.rotation.rotate_point(
        np.array([0, 0, 1])
    )

    projected_wrench_deadband_norm = (
        utils.compute_projected_wrench_deadband_norm(
            force_control_params.sensed_wrench_deadband,
            motion_direction_in_base,
        )
    )
    min_controllable_force = 2.0 * projected_wrench_deadband_norm

    self.validate_parameters(
        params,
        min_force=min_controllable_force,
        max_force=force_control_params.excessive_force_threshold,
    )

    cartesian_limits = robot_node.cartesian_limits

    tare_action = create_action_utils.create_tare_force_torque_sensor_action(
        action_id=ActionId.TARE, force_torque_sensor_part_name=ft_part_name
    )

    appoach_params = params.contact_hole_plane

    tip_t_peg = world.get_transform(
        node_a=robot_node.get_single_iso_flange_frame(),
        node_b=peg_node,
    )

    joint_limits = robot_node.joint_application_limits
    contact_stiffness = contact_stiffness_params.from_params(
        params.contact_stiffness
    )

    approach_action = create_action_utils.create_approach_contact_action(
        action_id=ActionId.APPROACH,
        joint_position_part_name=position_part_name,
        ft_sensor_part_name=ft_part_name,
        virtual_cartesian_inertia=force_control_params.virtual_inertia,
        contact_force=appoach_params.contact_force,
        motion_direction_in_base=motion_direction_in_base,
        mechanical_stiffness_at_contact=contact_stiffness,
        tool_translational_stiffness_in_nullspace=appoach_params.peg_translational_stiffness_in_nullspace,
        tool_rotational_stiffness_in_nullspace=appoach_params.peg_rotational_stiffness_in_nullspace,
        robot_tip_t_robot_tool=tip_t_peg,
        joint_limits=joint_limits,
        cartesian_limits=cartesian_limits,
        sensed_wrench_deadband=force_control_params.sensed_wrench_deadband,
    )

    approach_switching_force = max(
        appoach_params.contact_force * SWITCHING_FORCE_RATIO,
        min_controllable_force,
    )

    search_params = params.search_for_hole

    search_action = create_action_utils.create_pattern_search_action(
        action_id=ActionId.SEARCH,
        joint_position_part_name=position_part_name,
        ft_sensor_part_name=ft_part_name,
        x_size_m=search_params.lissajous_params.x_size,
        y_size_m=search_params.lissajous_params.y_size,
        search_velocity_m_s=search_params.lissajous_params.max_velocity,
        yaw_oscillation_amplitude_rad=search_params.peg_yaw_oscillation_amplitude,
        yaw_oscillation_frequency_hz=search_params.peg_yaw_oscillation_frequency,
        search_force_newton=search_params.contact_force,
        contact_stiffness=contact_stiffness,
        translational_virtual_inertia=force_control_params.virtual_translational_inertia,
        rotational_virtual_inertia=force_control_params.virtual_rotational_inertia,
        translational_virtual_stiffness_x_y=search_params.translational_virtual_stiffness_x_y,
        robot_tip_t_robot_tool=tip_t_peg,
        joint_limits=joint_limits,
        cartesian_limits=cartesian_limits,
        sensed_wrench_deadband=force_control_params.sensed_wrench_deadband,
        state_variable_config=(
            cartesian_impedance_pb2.StateVariableConfiguration(
                translational_distance_along=vector3_pb2.Vector3(
                    x=0.0, y=0.0, z=1.0
                ),
                time_window_for_maximum_displacement_sec=(
                    search_params.latch_detection.duration_sec
                ),
            )
        ),
    )

    push_params = params.push_peg

    push_action = create_action_utils.create_pattern_search_action(
        action_id=ActionId.PUSH,
        joint_position_part_name=position_part_name,
        ft_sensor_part_name=ft_part_name,
        x_size_m=push_params.lissajous_params.x_size,
        y_size_m=push_params.lissajous_params.y_size,
        search_velocity_m_s=push_params.lissajous_params.max_velocity,
        yaw_oscillation_amplitude_rad=push_params.peg_yaw_oscillation_amplitude,
        yaw_oscillation_frequency_hz=push_params.peg_yaw_oscillation_frequency,
        search_force_newton=push_params.push_force,
        contact_stiffness=contact_stiffness,
        translational_virtual_inertia=force_control_params.virtual_translational_inertia,
        rotational_virtual_inertia=force_control_params.virtual_rotational_inertia,
        robot_tip_t_robot_tool=tip_t_peg,
        joint_limits=joint_limits,
        cartesian_limits=cartesian_limits,
        sensed_wrench_deadband=force_control_params.sensed_wrench_deadband,
        state_variable_config=(
            cartesian_impedance_pb2.StateVariableConfiguration(
                translational_distance_along=vector3_pb2.Vector3(
                    x=0.0, y=0.0, z=1.0
                ),
                time_window_for_maximum_displacement_sec=(
                    push_params.latch_detection.duration_sec
                ),
            )
        ),
    )

    stop_action = create_action_utils.create_stop_action(
        action_id=ActionId.STOP,
        joint_position_part_name=position_part_name,
    )

    icon_client = icon_resolved_dependency.client

    execution_error = None

    with icon_client.start_session(
        [position_part_name, ft_part_name],
        context.logging_context.data_logger_context,
    ) as session:

      session.add_actions([
          tare_action,
          approach_action,
          search_action,
          push_action,
          stop_action,
      ])
      session.add_transition(tare_action, approach_action)
      session.add_transition(
          approach_action,
          search_action,
          icon_api.Condition.all_of([
              # The minimal approach time ensures that short force spikes
              # when starting the motion do not trigger the reaction. This
              # happens sometimes in simulation and makes the skill flaky.
              icon_api.Condition.is_greater_than(
                  cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS,
                  MIN_APPROACH_TIME_S,
              ),
              icon_api.Condition.is_greater_than(
                  cartesian_admittance_utils.StateVariables.SENSED_FORCE,
                  approach_switching_force,
              ),
          ]),
      )

      session.add_transition(
          search_action,
          push_action,
          condition=icon_api.Condition.is_greater_than(
              trajectory_admittance_utils.StateVariables.DISTANCE_TRAVELED,
              search_params.peg_z_displacement,
          ),
          callback=lambda *_: logging.info(
              "'distance_traveled' reached desired 'peg_z_displacement', search"
              " ended."
          ),
      )

      session.add_transition(
          search_action,
          push_action,
          condition=icon_api.Condition.is_less_than(
              cartesian_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW,
              search_params.latch_detection.bounded_displacement,
          ),
          callback=lambda *_: logging.info("Latch detected, search ended."),
      )

      session.add_transition(
          push_action,
          stop_action,
          condition=icon_api.Condition.all_of([
              icon_api.Condition.is_greater_than(
                  trajectory_admittance_utils.StateVariables.SENSED_FORCE,
                  push_params.push_force,
              ),
              icon_api.Condition.is_less_than(
                  trajectory_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW,
                  push_params.latch_detection.bounded_displacement,
              ),
          ]),
          callback=lambda *_: logging.info(
              "'sensed_force' reached desired 'push_force' and latch was"
              " detected, push ended."
          ),
      )
      session.add_transition(
          push_action,
          stop_action,
          icon_api.Condition.is_greater_than(
              trajectory_admittance_utils.StateVariables.DISTANCE_TRAVELED,
              push_params.peg_z_displacement,
          ),
          callback=lambda *_: logging.info(
              "'distance_traveled' reached 'peg_z_displacement', push ended."
          ),
      )

      def _set_approach_timeout_error(
          timestamp: datetime.datetime, from_action_id: int, to_action_id: int
      ):
        del timestamp, from_action_id, to_action_id
        nonlocal execution_error
        execution_error = TimeoutError(
            f"Robot did not made contact in {appoach_params.timeout_sec} s."
            " Increase contact_hole_plane.timeout_sec for a longer timeout or"
            " contact_hole_plane.contact_force for a faster approach motion."
        )

      session.add_transition(
          approach_action,
          stop_action,
          icon_api.Condition.is_greater_than(
              cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS,
              appoach_params.timeout_sec,
          ),
          _set_approach_timeout_error,
      )

      def _set_search_timeout_error(
          timestamp: datetime.datetime, from_action_id: int, to_action_id: int
      ):
        del timestamp, from_action_id, to_action_id
        nonlocal execution_error
        execution_error = TimeoutError(
            "Robot was not able to insert the peg in"
            f" {search_params.timeout_sec} s. Increase"
            " search_for_hole.timeout_sec for a longer search or modify"
            " search_for_hole params to improve the search."
        )

      session.add_transition(
          search_action,
          stop_action,
          icon_api.Condition.is_greater_than(
              cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS,
              search_params.timeout_sec,
          ),
          _set_search_timeout_error,
      )

      session.add_transition(
          push_action,
          stop_action,
          icon_api.Condition.is_greater_than(
              cartesian_admittance_utils.StateVariables.DISTANCE_TRAVELED,
              push_params.peg_z_displacement,
          ),
      )

      def _log_push_timeout(
          timestamp: datetime.datetime, from_action_id: int, to_action_id: int
      ):
        del timestamp, from_action_id, to_action_id
        logging.warning(
            "Push action timed out after %s s.", push_params.timeout_sec
        )

      # TODO(b/308161301): Test in hardware experiments if the success after
      # timeout works well.
      session.add_transition(
          push_action,
          stop_action,
          icon_api.Condition.is_greater_than(
              cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS,
              push_params.timeout_sec,
          ),
          _log_push_timeout,
      )

      icon_canceller = cancelation.IconSkillCanceller(
          session,
          context.canceller,
          tare_action,
          stop_action,
          success_condition=icon_api.Condition.is_true(
              stop_utils.StateVariables.IS_SETTLED
          ),
      )

      icon_canceller.start_and_wait()

    if execution_error is not None:
      logging.error(execution_error)
      raise execution_error
    if icon_canceller.was_canceled():
      raise skill_interface.SkillCancelledError(
          f"{id_utils.name_from(context.logging_context.skill_id)} was"
          " cancelled."
      )

    return None

  @decorators.overrides(skill_interface.Skill)
  def preview(
      self,
      request: skill_interface.PreviewRequest[
          insert_with_pattern_search_pb2.InsertWithPatternSearchParams
      ],
      context: skill_interface.PreviewContext,
  ) -> None:
    # TODO(b/308171759): Validate the parameters in preview after the force
    # control settings are accessible. Because the PreviewContext has no
    # resource_handles this is not possible at the moment.
    return None
