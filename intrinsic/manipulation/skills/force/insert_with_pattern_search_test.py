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

from collections.abc import Callable
from collections.abc import Mapping
from collections.abc import Sequence
import copy
import datetime
import logging
import operator
import threading
from unittest import mock

from absl.testing import absltest
from absl.testing import parameterized
from google.protobuf import any_pb2
import grpc
import hypothesis
from hypothesis import strategies
import numpy as np
from python.runfiles import runfiles
import timeout_decorator

from intrinsic.assets.proto.v1 import grpc_connection_pb2
from intrinsic.assets.proto.v1 import resolved_dependency_pb2
from intrinsic.icon.actions import cartesian_admittance_action_pb2
from intrinsic.icon.actions import cartesian_admittance_utils
from intrinsic.icon.actions import stop_utils
from intrinsic.icon.actions import tare_force_torque_sensor_pb2
from intrinsic.icon.actions import trajectory_admittance_action_pb2
from intrinsic.icon.actions import trajectory_admittance_utils
from intrinsic.icon.control.parts.hal.force_torque_sensor_part import hal_force_torque_sensor_part_config_pb2
from intrinsic.icon.equipment import force_control_settings_pb2
from intrinsic.icon.equipment import resolved_dependency_utils
from intrinsic.icon.proto import cart_space_pb2
from intrinsic.icon.proto import matrix_conversions
from intrinsic.icon.proto import part_status_pb2
from intrinsic.icon.proto.v1 import service_pb2
from intrinsic.icon.proto.v1 import types_pb2
from intrinsic.icon.python import icon_api
from intrinsic.icon.python.testing import channel_fake
from intrinsic.icon.python.testing import icon_fake
from intrinsic.kinematics.types import joint_limits_pb2
from intrinsic.manipulation.skills.force import contact_stiffness_params
from intrinsic.manipulation.skills.force import contact_stiffness_pb2
from intrinsic.manipulation.skills.force import insert_with_pattern_search
from intrinsic.manipulation.skills.force import insert_with_pattern_search_pb2
from intrinsic.skills.proto import footprint_pb2
from intrinsic.skills.python import skill_canceller
from intrinsic.skills.python import skill_interface
from intrinsic.skills.testing import skill_test_utils
from intrinsic.solutions.testing import compare
from intrinsic.util.grpc import connection
from intrinsic.world.proto import object_world_refs_pb2
from intrinsic.world.proto import object_world_service_pb2_grpc
from intrinsic.world.python import object_world_client
from intrinsic.world.python import object_world_ids
from intrinsic.world.python.testing import fake_world_service

_WORLD_ID = "my_world"
_ROBOT_NAME = "my_robot"
_OTHER_ROBOT_NAME = "other_robot"
_POSITION_PART_NAME = channel_fake.ARM_PART_NAME
_SECOND_POSITION_PART_NAME = "robot_arm_2"
_FT_SENSOR_PART_NAME = channel_fake.FORCE_TORQUE_SENSOR_PART_NAME
_SECOND_FT_SENSOR_PART_NAME = "ftsensor_2"
_TRANSLATIONAL_DOF = 3
_NUM_JOINTS = 6

_ARRAY_EQUAL_PRECISION = 5

_CARTESIAN_LIMITS = cart_space_pb2.CartesianLimits(
    min_translational_position=[-1.0] * _TRANSLATIONAL_DOF,
    max_translational_position=[1.0] * _TRANSLATIONAL_DOF,
    min_translational_velocity=[-1.0] * _TRANSLATIONAL_DOF,
    max_translational_velocity=[1.0] * _TRANSLATIONAL_DOF,
    min_translational_acceleration=[-10.0] * _TRANSLATIONAL_DOF,
    max_translational_acceleration=[10.0] * _TRANSLATIONAL_DOF,
    min_translational_jerk=[-100.0] * _TRANSLATIONAL_DOF,
    max_translational_jerk=[100.0] * _TRANSLATIONAL_DOF,
    max_rotational_velocity=1.0,
    max_rotational_acceleration=5.0,
)

_JOINT_LIMITS = joint_limits_pb2.JointLimitsUpdate(
    min_position=joint_limits_pb2.RepeatedDouble(values=[-0.4] * _NUM_JOINTS),
    max_position=joint_limits_pb2.RepeatedDouble(values=[0.4] * _NUM_JOINTS),
    max_velocity=joint_limits_pb2.RepeatedDouble(values=[2.5] * _NUM_JOINTS),
    max_acceleration=joint_limits_pb2.RepeatedDouble(
        values=[9.0] * _NUM_JOINTS
    ),
    max_jerk=joint_limits_pb2.RepeatedDouble(values=[12.0] * _NUM_JOINTS),
    max_effort=joint_limits_pb2.RepeatedDouble(values=[14.0] * _NUM_JOINTS),
)


def fuzz_settings(max_examples: int = 100) -> hypothesis.settings:
  return hypothesis.settings(
      deadline=datetime.timedelta(seconds=10.0),
      verbosity=hypothesis.Verbosity.verbose,
      max_examples=max_examples,
  )


_MAX_FORCE_LIMIT = 55.0


_FORCE_CONTROL_SETTINGS = force_control_settings_pb2.ForceControlSettings(
    excessive_force_threshold=_MAX_FORCE_LIMIT,
    excessive_torque_threshold=11.0,
    virtual_translational_inertia=1.0,
    virtual_rotational_inertia=1.0,
    sensed_wrench_deadband=cart_space_pb2.Wrench(x=1.5, y=1.5, z=1.5),
)

# Wrench reported by the fake ICON server for the force-torque sensor part
# used by the skill, to verify which part the skill used.
_STOP_WRENCH_AT_TIP = cart_space_pb2.Wrench(x=1, y=2, z=3, rx=4, ry=5, rz=6)


def _make_icon_resolved_dependency(
    grpc_port: int,
) -> resolved_dependency_pb2.ResolvedDependency:
  """Returns a resolved dependency pointing at the ICON server on `grpc_port`."""
  return resolved_dependency_pb2.ResolvedDependency(
      interfaces={
          "grpc://intrinsic_proto.icon.v1.IconApi": resolved_dependency_pb2.ResolvedDependency.Interface(
              grpc=resolved_dependency_pb2.ResolvedDependency.Interface.Grpc(
                  connection=grpc_connection_pb2.GrpcConnection(
                      address=f"localhost:{grpc_port}"
                  )
              )
          )
      }
  )


def _build_part_configs(
    *,
    arm_hardware_resource_name: str = _ROBOT_NAME,
    multi_arm: bool = False,
    ft_part_type_name: str = (
        resolved_dependency_utils.HAL_FORCE_TORQUE_SENSOR_PART_TYPE_NAME
    ),
    multi_ft_sensor: bool = False,
    include_force_control_settings: bool = True,
) -> list[types_pb2.PartConfig]:
  """Returns ICON part configs with arm and force-torque sensor parts.

  Args:
    arm_hardware_resource_name: The hardware resource name of the arm part.
    multi_arm: Whether to add a second arm part for `_OTHER_ROBOT_NAME`.
    ft_part_type_name: The part type name of the force-torque sensor part.
    multi_ft_sensor: Whether to add a second force-torque sensor part.
    include_force_control_settings: Whether the force-torque sensor part config
      sets `force_control_settings`.
  """
  part_configs = list(channel_fake.default_part_configs())
  arm_config = None
  ft_config = None
  for config in part_configs:
    if config.name == _POSITION_PART_NAME:
      config.part_type_name = resolved_dependency_utils.HAL_ARM_PART_TYPE_NAME
      config.hardware_resource_name = arm_hardware_resource_name
      arm_config = config
    elif config.name == _FT_SENSOR_PART_NAME:
      config.part_type_name = ft_part_type_name
      config.config.Pack(
          hal_force_torque_sensor_part_config_pb2.HalForceTorqueSensorPartConfig(
              force_control_settings=(
                  _FORCE_CONTROL_SETTINGS
                  if include_force_control_settings
                  else None
              )
          )
      )
      ft_config = config
  assert arm_config is not None and ft_config is not None
  if multi_arm:
    second_arm = copy.deepcopy(arm_config)
    second_arm.name = _SECOND_POSITION_PART_NAME
    second_arm.hardware_resource_name = _OTHER_ROBOT_NAME
    part_configs.append(second_arm)
  if multi_ft_sensor:
    second_ft = copy.deepcopy(ft_config)
    second_ft.name = _SECOND_FT_SENSOR_PART_NAME
    second_ft.part_type_name = (
        resolved_dependency_utils.HAL_FORCE_TORQUE_SENSOR_PART_TYPE_NAME
    )
    part_configs.append(second_ft)
  return part_configs


def _robot_object_reference(
    object_name: str = _ROBOT_NAME,
) -> object_world_refs_pb2.ObjectReference:
  return object_world_refs_pb2.ObjectReference(
      by_name=object_world_refs_pb2.ObjectReferenceByName(
          object_name=object_name
      )
  )


def optional_positive_float(
    max_value: float = None,
) -> strategies.SearchStrategy:
  return strategies.floats(
      min_value=0.0,
      max_value=max_value,
      allow_nan=False,
      allow_infinity=False,
      exclude_min=True,
  )


def _optional_float_range(
    min_value: float, max_value: float
) -> strategies.SearchStrategy:
  return strategies.floats(
      min_value=min_value,
      max_value=max_value,
      allow_nan=False,
      allow_infinity=False,
      exclude_min=True,
  )


def _out_of_range_float(
    min_value: float,
    max_value: float,
    exclude_min: bool = True,
) -> strategies.SearchStrategy:
  return strategies.one_of(
      strategies.floats(max_value=min_value, exclude_max=exclude_min),
      strategies.floats(min_value=max_value, exclude_min=True),
  )


@strategies.composite
def valid_params_proto(
    draw: strategies.DrawFn,
) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
  params = insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
  params.contact_hole_plane.contact_force = draw(
      _optional_float_range(min_value=3.0, max_value=_MAX_FORCE_LIMIT)
  )
  params.contact_hole_plane.timeout_sec = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      )
  )
  params.contact_hole_plane.peg_translational_stiffness_in_nullspace = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_STIFFNESS,
          max_value=insert_with_pattern_search.MAX_STIFFNESS,
      )
  )
  params.contact_hole_plane.peg_rotational_stiffness_in_nullspace = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_STIFFNESS,
          max_value=insert_with_pattern_search.MAX_STIFFNESS,
      )
  )

  params.search_for_hole.contact_force = draw(
      _optional_float_range(min_value=3.0, max_value=_MAX_FORCE_LIMIT)
  )
  params.search_for_hole.lissajous_params.x_size = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      )
  )
  params.search_for_hole.lissajous_params.y_size = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      )
  )
  params.search_for_hole.lissajous_params.max_velocity = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_SEARCH_VELOCITY_M_S,
          max_value=insert_with_pattern_search.MAX_SEARCH_VELOCITY_M_S,
      )
  )
  params.search_for_hole.peg_rotational_stiffness_in_nullspace = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_STIFFNESS,
          max_value=insert_with_pattern_search.MAX_STIFFNESS,
      )
  )
  params.search_for_hole.peg_yaw_oscillation_frequency = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_FREQUENCY_HZ,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_FREQUENCY_HZ,
      )
  )
  params.search_for_hole.peg_yaw_oscillation_amplitude = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
      )
  )
  params.search_for_hole.peg_z_displacement = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      )
  )
  params.search_for_hole.latch_detection.bounded_displacement = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      )
  )
  params.search_for_hole.latch_detection.duration_sec = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_LATCH_DETECTION_DURATION_S,
          max_value=insert_with_pattern_search.MAX_LATCH_DETECTION_DURATION_S,
      )
  )
  params.search_for_hole.timeout_sec = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      )
  )
  params.search_for_hole.translational_virtual_stiffness_x_y = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_STIFFNESS,
          max_value=insert_with_pattern_search.MAX_STIFFNESS,
      )
  )

  params.push_peg.push_force = draw(
      _optional_float_range(min_value=3.0, max_value=_MAX_FORCE_LIMIT)
  )
  params.push_peg.peg_z_displacement = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      )
  )
  params.push_peg.timeout_sec = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      )
  )

  params.push_peg.lissajous_params.x_size = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      )
  )
  params.push_peg.lissajous_params.y_size = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      )
  )
  params.push_peg.lissajous_params.max_velocity = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_SEARCH_VELOCITY_M_S,
          max_value=insert_with_pattern_search.MAX_SEARCH_VELOCITY_M_S,
      )
  )
  params.push_peg.peg_yaw_oscillation_frequency = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_FREQUENCY_HZ,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_FREQUENCY_HZ,
      )
  )
  params.push_peg.peg_yaw_oscillation_amplitude = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
      )
  )
  params.push_peg.latch_detection.bounded_displacement = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      )
  )
  params.push_peg.latch_detection.duration_sec = draw(
      _optional_float_range(
          min_value=insert_with_pattern_search.MIN_LATCH_DETECTION_DURATION_S,
          max_value=insert_with_pattern_search.MAX_LATCH_DETECTION_DURATION_S,
      )
  )

  params.contact_stiffness.CopyFrom(
      draw(
          strategies.sampled_from([
              contact_stiffness_pb2.ContactStiffnessParams(
                  mechanical_stiffness_at_contact=draw(
                      _optional_float_range(
                          min_value=insert_with_pattern_search.MIN_STIFFNESS,
                          max_value=insert_with_pattern_search.MAX_STIFFNESS,
                      )
                  )
              ),
              contact_stiffness_pb2.ContactStiffnessParams(
                  default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_LOW
              ),
              contact_stiffness_pb2.ContactStiffnessParams(
                  default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
              ),
              contact_stiffness_pb2.ContactStiffnessParams(
                  default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH
              ),
          ]),
      )
  )

  return params


@strategies.composite
def invalid_params_strategy(
    draw: strategies.DrawFn,
    field: str,
    value: strategies.SearchStrategy,
) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
  params = insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
  splits = field.rsplit(".", 1)
  if len(splits) == 1:
    parent = params
    field_name = splits[0]
  else:
    parent_name, field_name = splits
    parent = operator.attrgetter(parent_name)(params)
  setattr(parent, field_name, draw(value))

  return params


@strategies.composite
def invalid_params_proto(
    draw: strategies.DrawFn,
) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
  param_map = {
      "contact_hole_plane.contact_force": _out_of_range_float(
          min_value=3.0,
          max_value=_MAX_FORCE_LIMIT,
      ),
      "contact_hole_plane.timeout_sec": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      ),
      "contact_hole_plane.peg_translational_stiffness_in_nullspace": (
          _out_of_range_float(
              min_value=insert_with_pattern_search.MIN_STIFFNESS,
              max_value=insert_with_pattern_search.MAX_STIFFNESS,
          )
      ),
      "contact_hole_plane.peg_rotational_stiffness_in_nullspace": (
          _out_of_range_float(
              min_value=insert_with_pattern_search.MIN_STIFFNESS,
              max_value=insert_with_pattern_search.MAX_STIFFNESS,
          )
      ),
      "search_for_hole.contact_force": _out_of_range_float(
          min_value=3.0,
          max_value=_MAX_FORCE_LIMIT,
      ),
      "search_for_hole.lissajous_params.x_size": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      ),
      "search_for_hole.lissajous_params.y_size": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      ),
      "search_for_hole.lissajous_params.max_velocity": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_SEARCH_VELOCITY_M_S,
          max_value=insert_with_pattern_search.MAX_SEARCH_VELOCITY_M_S,
      ),
      "search_for_hole.peg_rotational_stiffness_in_nullspace": (
          _out_of_range_float(
              min_value=insert_with_pattern_search.MIN_STIFFNESS,
              max_value=insert_with_pattern_search.MAX_STIFFNESS,
          )
      ),
      "search_for_hole.peg_yaw_oscillation_frequency": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_FREQUENCY_HZ,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_FREQUENCY_HZ,
      ),
      "search_for_hole.peg_yaw_oscillation_amplitude": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
      ),
      "search_for_hole.peg_z_displacement": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      ),
      "search_for_hole.latch_detection.bounded_displacement": (
          _out_of_range_float(
              min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
              max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
          )
      ),
      "search_for_hole.latch_detection.duration_sec": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_LATCH_DETECTION_DURATION_S,
          max_value=insert_with_pattern_search.MAX_LATCH_DETECTION_DURATION_S,
      ),
      "search_for_hole.timeout_sec": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      ),
      "search_for_hole.translational_virtual_stiffness_x_y": (
          _out_of_range_float(
              min_value=insert_with_pattern_search.MIN_STIFFNESS,
              max_value=insert_with_pattern_search.MAX_STIFFNESS,
          )
      ),
      "push_peg.push_force": _out_of_range_float(
          min_value=3.0,
          max_value=_MAX_FORCE_LIMIT,
      ),
      "push_peg.peg_z_displacement": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      ),
      "push_peg.timeout_sec": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_TIMEOUT_S,
          max_value=insert_with_pattern_search.MAX_TIMEOUT_S,
      ),
      "push_peg.lissajous_params.x_size": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      ),
      "push_peg.lissajous_params.y_size": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_PATTERN_SIZE_M,
          max_value=insert_with_pattern_search.MAX_PATTERN_SIZE_M,
      ),
      "push_peg.lissajous_params.max_velocity": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_SEARCH_VELOCITY_M_S,
          max_value=insert_with_pattern_search.MAX_SEARCH_VELOCITY_M_S,
      ),
      "push_peg.peg_yaw_oscillation_frequency": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_FREQUENCY_HZ,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_FREQUENCY_HZ,
      ),
      "push_peg.peg_yaw_oscillation_amplitude": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_YAW_OSCILLATION_AMPLITUDE_RAD,
          max_value=insert_with_pattern_search.MAX_YAW_OSCILLATION_AMPLITUDE_RAD,
      ),
      "push_peg.latch_detection.bounded_displacement": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_DISPLACEMENT_M,
          max_value=insert_with_pattern_search.MAX_DISPLACEMENT_M,
      ),
      "push_peg.latch_detection.duration_sec": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_LATCH_DETECTION_DURATION_S,
          max_value=insert_with_pattern_search.MAX_LATCH_DETECTION_DURATION_S,
      ),
      "contact_stiffness.mechanical_stiffness_at_contact": _out_of_range_float(
          min_value=insert_with_pattern_search.MIN_STIFFNESS,
          max_value=insert_with_pattern_search.MAX_STIFFNESS,
      ),
  }

  invalid_params = []

  for field, value in param_map.items():
    invalid_params.append(invalid_params_strategy(field, value))

  return draw(strategies.one_of(*invalid_params))


class DefaultBehaviorBuilder:

  def __init__(self, test_case: absltest.TestCase):
    self._session_behavior = icon_fake.SessionBehavior()
    self._test_case = test_case

  def with_tare_action(self) -> "DefaultBehaviorBuilder":
    def check_tare_arguments(any_params: any_pb2.Any):
      params = tare_force_torque_sensor_pb2.TareForceTorqueSensorParams()
      self._test_case.assertTrue(any_params.Unpack(params))

    self._session_behavior.expect_action(
        insert_with_pattern_search.ActionId.TARE,
        icon_fake.ActionBehavior(
            report_state_variables=[{"intrinsic.is_done": True}],
            parameter_checker=check_tare_arguments,
        ),
    )
    return self

  def _check_limits(
      self,
      cartesian_limits: cart_space_pb2.CartesianLimits,
      joint_limits: joint_limits_pb2.JointLimits,
  ):
    want_cartesian_limits = cart_space_pb2.CartesianLimits()
    want_cartesian_limits.CopyFrom(_CARTESIAN_LIMITS)

    limit_tolerance = 1e-5
    compare.assertProto2Equal(
        self._test_case,
        cartesian_limits,
        want_cartesian_limits,
        rtol=limit_tolerance,
    )
    compare.assertProto2Equal(
        self._test_case,
        joint_limits,
        _JOINT_LIMITS,
    )

  def with_approach_action(
      self,
      skill_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      report_state_variables: Mapping[str, bool | float] | None = None,
      expected_stiffness: np.ndarray | None = None,
      expected_damping: np.ndarray | None = None,
  ) -> "DefaultBehaviorBuilder":
    def check_contact_arguments(any_params: any_pb2.Any):
      admittance_params = (
          cartesian_admittance_action_pb2.CartesianAdmittanceActionFixedParams()
      )
      self._test_case.assertTrue(
          any_params.Unpack(admittance_params),
          msg="Failed to unpack parameters",
      )
      action_params = admittance_params.cartesian_impedance_parameters

      cartesian_target = action_params.cartesian_target
      self._test_case.assertAlmostEqual(
          cartesian_target.tool_reference_wrench.x,
          0.0,
          msg="tool_reference_wrench.x",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.tool_reference_wrench.y,
          skill_params.contact_hole_plane.contact_force,
          msg="tool_reference_wrench.y",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.tool_reference_wrench.z,
          0.0,
          msg="tool_reference_wrench.z",
      )
      self._test_case.assertFalse(
          cartesian_target.HasField("task_t_tool_reference_pose"),
          msg="task_t_tool_reference_pose",
      )
      self._test_case.assertFalse(
          cartesian_target.HasField("tool_reference_twist"),
          msg="tool_reference_twist",
      )
      self._test_case.assertFalse(
          cartesian_target.HasField("tool_reference_acceleration"),
          msg="tool_reference_acceleration",
      )

      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.pos.x,
          0.0,
          msg="robot_tip_t_robot_tool.pos.x",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.pos.y,
          0.0,
          msg="robot_tip_t_robot_tool.pos.y",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.pos.z,
          0.0,
          msg="robot_tip_t_robot_tool.pos.z",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.rot.qw,
          1.0,
          msg="robot_tip_t_robot_tool.rot.qw",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.rot.qx,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qx",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.rot.qy,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qy",
      )
      self._test_case.assertAlmostEqual(
          cartesian_target.robot_tip_t_robot_tool.rot.qz,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qz",
      )

      # Do not check stiffness and damping by default, because the calculation
      # is complicated.
      if expected_stiffness is None:
        self._test_case.assertTrue(
            cartesian_target.HasField("cartesian_stiffness")
        )
      else:
        stiffness = matrix_conversions.to_ndarray(
            cartesian_target.cartesian_stiffness
        )
        np.testing.assert_array_almost_equal(
            stiffness, expected_stiffness, decimal=_ARRAY_EQUAL_PRECISION
        )

      if expected_damping is None:
        self._test_case.assertTrue(
            cartesian_target.HasField("cartesian_damping")
        )
      else:
        damping = matrix_conversions.to_ndarray(
            cartesian_target.cartesian_damping
        )
        np.testing.assert_array_almost_equal(
            damping, expected_damping, decimal=_ARRAY_EQUAL_PRECISION
        )

      self._test_case.assertFalse(
          cartesian_target.HasField("wrench_selection_matrix"),
          msg="wrench_selection_matrix",
      )

      self._test_case.assertFalse(
          action_params.HasField("nullspace_target"), msg="nullspace_target"
      )

      algorithm_configuration = action_params.algorithm_configuration
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.x,
          1.5,
          msg="sensed_wrench_deadband.x",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.y,
          1.5,
          msg="sensed_wrench_deadband.y",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.z,
          1.5,
          msg="sensed_wrench_deadband.z",
      )

      self._check_limits(
          action_params.constraints.cartesian_limits,
          action_params.constraints.joint_limits,
      )

    if report_state_variables is None:
      state_variables = [{
          cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
              2.0 * insert_with_pattern_search.MIN_APPROACH_TIME_S
          ),
          cartesian_admittance_utils.StateVariables.SENSED_FORCE: (
              skill_params.contact_hole_plane.contact_force
          ),
      }]
    else:
      state_variables = [report_state_variables]

    self._session_behavior.expect_action(
        insert_with_pattern_search.ActionId.APPROACH,
        icon_fake.ActionBehavior(
            report_state_variables=state_variables,
            parameter_checker=check_contact_arguments,
        ),
    )

    return self

  def with_search_action(
      self,
      skill_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      report_state_variables: Mapping[str, bool | float] | None = None,
      on_start: Callable[[], None] | None = None,
  ) -> "DefaultBehaviorBuilder":
    """Adds an expected SEARCH action behavior to the session.

    Args:
      skill_params: The skill parameters used to validate the action parameters.
      report_state_variables: Optional state variables to report for the SEARCH
        action. If None, reports default state variables that complete the
        search phase.
      on_start: Optional callback invoked when the SEARCH action becomes active.

    Returns:
      Self for method chaining.
    """

    def check_contact_arguments(any_params: any_pb2.Any):
      params = (
          trajectory_admittance_action_pb2.TrajectoryAdmittanceActionFixedParams()
      )

      self._test_case.assertTrue(
          any_params.Unpack(params),
          msg="Failed to unpack parameters",
      )

      pattern_params = params.lissajous_search_pattern

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.x_size,
          skill_params.search_for_hole.lissajous_params.x_size,
      )

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.y_size,
          skill_params.search_for_hole.lissajous_params.y_size,
      )

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.max_velocity,
          skill_params.search_for_hole.lissajous_params.max_velocity,
      )

      self._test_case.assertEqual(
          pattern_params.yaw_oscillation_amplitude_rad,
          skill_params.search_for_hole.peg_yaw_oscillation_amplitude,
      )

      self._test_case.assertEqual(
          pattern_params.yaw_oscillation_frequency_hz,
          skill_params.search_for_hole.peg_yaw_oscillation_frequency,
      )

      self._test_case.assertEqual(
          pattern_params.search_force_newton,
          skill_params.search_for_hole.contact_force,
      )

      expected_stiffness = contact_stiffness_params.from_params(
          skill_params.contact_stiffness
      )
      self._test_case.assertEqual(
          pattern_params.contact_stiffness,
          expected_stiffness,
      )

      self._test_case.assertEqual(
          pattern_params.translational_virtual_inertia, 1.0
      )
      self._test_case.assertEqual(
          pattern_params.rotational_virtual_inertia, 1.0
      )

      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.x,
          0.0,
          msg="robot_tip_t_robot_tool.pos.x",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.y,
          0.0,
          msg="robot_tip_t_robot_tool.pos.y",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.z,
          0.0,
          msg="robot_tip_t_robot_tool.pos.z",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qw,
          1.0,
          msg="robot_tip_t_robot_tool.rot.qw",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qx,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qx",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qy,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qy",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qz,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qz",
      )

      algorithm_configuration = params.algorithm_configuration
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.x,
          1.5,
          msg="sensed_wrench_deadband.x",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.y,
          1.5,
          msg="sensed_wrench_deadband.y",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.z,
          1.5,
          msg="sensed_wrench_deadband.z",
      )

      self._check_limits(
          params.constraints.cartesian_limits,
          params.constraints.joint_limits,
      )

    if report_state_variables is None:
      state_variables = [{
          cartesian_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
              1.1 * skill_params.search_for_hole.peg_z_displacement
          ),
          cartesian_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
              0.0
          ),
      }]
    else:
      state_variables = [report_state_variables]

    self._session_behavior.expect_action(
        insert_with_pattern_search.ActionId.SEARCH,
        icon_fake.ActionBehavior(
            report_state_variables=state_variables,
            parameter_checker=check_contact_arguments,
            on_start=on_start,
        ),
    )

    return self

  def with_push_action(
      self,
      skill_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      report_state_variables: Mapping[str, bool | float] | None = None,
  ) -> "DefaultBehaviorBuilder":
    def check_arguments(any_params: any_pb2.Any):
      params = (
          trajectory_admittance_action_pb2.TrajectoryAdmittanceActionFixedParams()
      )
      self._test_case.assertTrue(
          any_params.Unpack(params),
          msg="Failed to unpack parameters",
      )

      pattern_params = params.lissajous_search_pattern

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.x_size,
          skill_params.push_peg.lissajous_params.x_size,
      )

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.y_size,
          skill_params.push_peg.lissajous_params.y_size,
      )

      self._test_case.assertEqual(
          pattern_params.search_pattern_2d.max_velocity,
          skill_params.push_peg.lissajous_params.max_velocity,
      )

      self._test_case.assertEqual(
          pattern_params.yaw_oscillation_amplitude_rad,
          skill_params.push_peg.peg_yaw_oscillation_amplitude,
      )

      self._test_case.assertEqual(
          pattern_params.yaw_oscillation_frequency_hz,
          skill_params.push_peg.peg_yaw_oscillation_frequency,
      )

      self._test_case.assertEqual(
          pattern_params.search_force_newton,
          skill_params.push_peg.push_force,
      )

      expected_stiffness = contact_stiffness_params.from_params(
          skill_params.contact_stiffness
      )
      self._test_case.assertEqual(
          pattern_params.contact_stiffness,
          expected_stiffness,
      )

      self._test_case.assertEqual(
          pattern_params.translational_virtual_inertia, 1.0
      )
      self._test_case.assertEqual(
          pattern_params.rotational_virtual_inertia, 1.0
      )

      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.x,
          0.0,
          msg="robot_tip_t_robot_tool.pos.x",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.y,
          0.0,
          msg="robot_tip_t_robot_tool.pos.y",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.pos.z,
          0.0,
          msg="robot_tip_t_robot_tool.pos.z",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qw,
          1.0,
          msg="robot_tip_t_robot_tool.rot.qw",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qx,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qx",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qy,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qy",
      )
      self._test_case.assertAlmostEqual(
          pattern_params.robot_tip_t_robot_tool.rot.qz,
          0.0,
          msg="robot_tip_t_robot_tool.rot.qz",
      )

      algorithm_configuration = params.algorithm_configuration
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.x,
          1.5,
          msg="sensed_wrench_deadband.x",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.y,
          1.5,
          msg="sensed_wrench_deadband.y",
      )
      self._test_case.assertAlmostEqual(
          algorithm_configuration.sensed_wrench_deadband.z,
          1.5,
          msg="sensed_wrench_deadband.z",
      )

      self._check_limits(
          params.constraints.cartesian_limits,
          params.constraints.joint_limits,
      )

    if report_state_variables is None:
      state_variables = [{
          trajectory_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
              1.1 * skill_params.push_peg.peg_z_displacement
          ),
          trajectory_admittance_utils.StateVariables.SENSED_FORCE: (
              1.1 * skill_params.push_peg.push_force
          ),
          trajectory_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
              1000.0
          ),
      }]
    else:
      state_variables = [report_state_variables]

    self._session_behavior.expect_action(
        insert_with_pattern_search.ActionId.PUSH,
        icon_fake.ActionBehavior(
            report_state_variables=state_variables,
            parameter_checker=check_arguments,
        ),
    )

    return self

  def with_stop_action(
      self, ft_part_name: str | None = None
  ) -> "DefaultBehaviorBuilder":
    """Adds an expected STOP action behavior to the session.

    Args:
      ft_part_name: If set, the STOP action sets `_STOP_WRENCH_AT_TIP` as the
        status of this force-torque sensor part.

    Returns:
      Self for method chaining.
    """

    def check_stop_arguments(any_params: any_pb2.Any):
      self._test_case.assertEqual(any_params, any_pb2.Any())

    robot_status = None
    if ft_part_name is not None:
      robot_status = service_pb2.GetStatusResponse(
          part_status={
              ft_part_name: part_status_pb2.PartStatus(
                  wrench_at_tip=_STOP_WRENCH_AT_TIP
              )
          }
      )

    self._session_behavior.expect_action(
        insert_with_pattern_search.ActionId.STOP,
        icon_fake.ActionBehavior(
            report_state_variables=[{
                stop_utils.StateVariables.IS_SETTLED: True,
                "intrinsic.is_done": True,
            }],
            parameter_checker=check_stop_arguments,
            set_robot_status=robot_status,
        ),
    )

    return self

  def build(self) -> icon_fake.SessionBehavior:
    return self._session_behavior


class InsertWithPatternSearch2Test(parameterized.TestCase):

  @classmethod
  def setUpClass(cls):
    super().setUpClass()

  def setUp(self):
    super().setUp()

    manifest_path = runfiles.Create().Rlocation(
        "intrinsic-core/intrinsic/manipulation/skills/force/"
        "insert_with_pattern_search_manifest.pbbin"
    )
    self._manifest = skill_test_utils.get_skill_manifest(manifest_path)

    self._world_service = fake_world_service.FakeWorldService.create()
    self._object_world_stub = (
        object_world_service_pb2_grpc.ObjectWorldServiceStub(
            grpc.secure_channel(
                self._world_service.get_address(),
                grpc.local_channel_credentials(),
            )
        )
    )
    self._motion_planner_stub = mock.MagicMock()
    self._create_initial_world()
    self._world = object_world_client.ObjectWorldClient(
        _WORLD_ID, self._object_world_stub
    )

    robot = self._world.get_kinematic_object(_ROBOT_NAME)
    self._world.update_kinematic_object_cartesian_limits(
        robot, _CARTESIAN_LIMITS
    )
    self._world.update_joint_application_limits(robot, _JOINT_LIMITS)

  def _create_initial_world(self) -> None:
    filename = runfiles.Create().Rlocation(
        "intrinsic-core/intrinsic/skills/apps/test_data/ur5e_world.gzf"
    )
    self._world_service.add_world_from_file(_WORLD_ID, filename)

  def _get_default_parameters(
      self,
  ) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
    default_params = self._manifest.parameter.default_value
    params = insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    default_params.Unpack(params)
    return params

  def _build_execute_context(
      self,
      canceller: skill_canceller.SkillCanceller = None,
  ) -> skill_interface.ExecuteContext:
    return skill_test_utils.make_test_execute_context(
        canceller=canceller,
        object_world=self._world,
        logging_context=(
            skill_test_utils.make_test_skill_logging_context_from_manifest(
                self._manifest
            )
        ),
    )

  def _merge_default_params(
      self,
      test_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
    params = self._get_default_parameters()

    params.peg.CopyFrom(
        self._world.get_transform_node(
            self._world.get_frame(
                object_world_ids.FrameName("flange"),
                object_world_ids.WorldObjectName(_ROBOT_NAME),
            ).id
        ).transform_node_reference,
    )
    params.MergeFrom(test_params)
    return params

  @timeout_decorator.timeout(seconds=5.0)
  def _execute_skill(
      self,
      params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      session_behavior: icon_fake.SessionBehavior | None = None,
      canceller: skill_canceller.SkillCanceller | None = None,
      part_configs: Sequence[types_pb2.PartConfig] | None = None,
      include_robot: bool = True,
  ) -> icon_api.Client:
    """Executes the skill against a fake ICON server.

    Args:
      params: The skill parameters. `robot` is set to point at the fake ICON
        server if `include_robot` is True.
      session_behavior: The expected ICON session behavior.
      canceller: Optional canceller for the execute context.
      part_configs: The part configs of the fake ICON server. Defaults to
        `_build_part_configs()`.
      include_robot: Whether to set the `robot` dependency in `params`.

    Returns:
      An ICON client connected to the fake ICON server.
    """
    # Keep a reference to the fake so that it outlives this method.
    self._icon = icon_fake.IconFake()
    if session_behavior is not None:
      self._icon.expect_session(session_behavior)
    icon_port = self._icon.start(
        part_configs=(
            _build_part_configs() if part_configs is None else part_configs
        )
    )

    request_params = copy.deepcopy(params)
    if include_robot:
      request_params.robot.CopyFrom(_make_icon_resolved_dependency(icon_port))

    insert_with_pattern_search.InsertWithPatternSearch().execute(
        skill_test_utils.make_test_execute_request(params=request_params),
        self._build_execute_context(canceller),
    )

    return icon_api.Client.connect_with_params(
        connection.ConnectionParams.local_port(icon_port)
    )

  def _preview_skill(
      self, params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams
  ) -> None:
    skill = insert_with_pattern_search.InsertWithPatternSearch()

    request = skill_test_utils.make_test_preview_request(params=params)
    context = skill_test_utils.make_test_preview_context()

    skill.preview(request, context)

  def create_default_behaviour(
      self,
      params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ) -> icon_fake.SessionBehavior:
    skill_params = self._get_default_parameters()
    skill_params.MergeFrom(params)

    return (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(skill_params)
        .with_search_action(skill_params)
        .with_push_action(skill_params)
        .with_stop_action()
        .build()
    )

  def test_default_params_executes_successfully(
      self,
  ):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = self.create_default_behaviour(params)

    self._execute_skill(params, session_behavior)

  def test_params_without_peg_raises_error(
      self,
  ):
    params = self._get_default_parameters()
    session_behavior = self.create_default_behaviour(params)

    with self.assertRaisesRegex(ValueError, "peg must be set."):
      self._execute_skill(params, session_behavior)

  @hypothesis.given(
      test_params=valid_params_proto(),
  )
  @hypothesis.example(
      test_params=insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
  )
  @hypothesis.example(
      test_params=insert_with_pattern_search_pb2.InsertWithPatternSearchParams(
          contact_stiffness=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_LOW
              )
          )
      )
  )
  @hypothesis.example(
      test_params=insert_with_pattern_search_pb2.InsertWithPatternSearchParams(
          contact_stiffness=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
              )
          )
      )
  )
  @hypothesis.example(
      test_params=insert_with_pattern_search_pb2.InsertWithPatternSearchParams(
          contact_stiffness=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH
              )
          )
      )
  )
  @fuzz_settings(max_examples=30)
  def test_valid_params_executes_successfully(
      self,
      test_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ):
    params = self._merge_default_params(test_params)

    session_behavior = self.create_default_behaviour(params)

    self._execute_skill(params, session_behavior)

  @hypothesis.given(
      test_params=valid_params_proto(),
  )
  @hypothesis.example(
      test_params=insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
  )
  @fuzz_settings(max_examples=200)
  def test_valid_params_previews_successfully(
      self,
      test_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ):
    params = self._merge_default_params(test_params)

    self._preview_skill(params)

  @hypothesis.given(
      test_params=invalid_params_proto(),
  )
  @fuzz_settings()
  def test_invalid_params_execute_fails_with_invalid_params_error(
      self,
      test_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ):
    params = self._merge_default_params(test_params)

    with self.assertRaisesRegex(
        ValueError, "(but must be positive|but must be between)"
    ):
      self._execute_skill(params)

  @hypothesis.given(
      test_params=invalid_params_proto(),
  )
  @fuzz_settings(max_examples=200)
  def test_invalid_params_preview_fails_with_invalid_params_error(
      self,
      test_params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
  ):
    params = self._merge_default_params(test_params)

    # Because of b/308171759 preview cannot access the force control settings
    # and no useful preview is possible. Only test that it does not raise errors
    # here.
    self._preview_skill(params)

  def test_execute_timeout_in_approach_raises_error(self):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(
            params,
            {
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    1.1 * params.contact_hole_plane.timeout_sec
                ),
                cartesian_admittance_utils.StateVariables.SENSED_FORCE: 0.0,
            },
        )
        .with_stop_action()
        .build()
    )

    with self.assertRaisesRegex(
        TimeoutError,
        "Robot did not made contact in"
        f" {params.contact_hole_plane.timeout_sec} s. Increase"
        " contact_hole_plane.timeout_sec for a longer timeout or"
        " contact_hole_plane.contact_force for a faster approach motion.",
    ):
      self._execute_skill(params, session_behavior)

  def test_execute_timeout_in_search_raises_error(self):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_search_action(
            params,
            {
                cartesian_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
                    0.0
                ),
                cartesian_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
                    1.1
                    * params.search_for_hole.latch_detection.bounded_displacement
                ),
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    1.1 * params.search_for_hole.timeout_sec
                ),
            },
        )
        .with_stop_action()
        .build()
    )

    with self.assertRaisesRegex(
        TimeoutError,
        "Robot was not able to insert the peg in"
        f" {params.search_for_hole.timeout_sec} s. Increase"
        " search_for_hole.timeout_sec for a longer search or modify"
        " search_for_hole params to improve the search.",
    ):
      self._execute_skill(params, session_behavior)

  def test_execute_timeout_in_push_succeeds(self):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_search_action(params)
        .with_push_action(
            params,
            {
                cartesian_admittance_utils.StateVariables.IS_SETTLED: False,
                cartesian_admittance_utils.StateVariables.SENSED_FORCE: (
                    0.9 * params.push_peg.push_force
                ),
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    1.1 * params.push_peg.timeout_sec
                ),
            },
        )
        .with_stop_action()
        .build()
    )

    self._execute_skill(params, session_behavior)

  def test_search_latch_detection_works(
      self,
  ):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_search_action(
            params,
            {
                cartesian_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
                    0.9 * params.search_for_hole.peg_z_displacement
                ),
                cartesian_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
                    0.9
                    * params.search_for_hole.latch_detection.bounded_displacement
                ),
            },
        )
        .with_push_action(params)
        .with_stop_action()
        .build()
    )

    self._execute_skill(params, session_behavior)

  def test_can_be_cancelled(self):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )
    params.search_for_hole.timeout_sec = 2.0

    search_started = threading.Event()
    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_search_action(
            params,
            {
                trajectory_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
                    0.0
                ),
                trajectory_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
                    1.1
                    * params.search_for_hole.latch_detection.bounded_displacement
                ),
                trajectory_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    0.1 * params.search_for_hole.timeout_sec
                ),
            },
            on_start=search_started.set,
        )
        .with_stop_action()
        .build()
    )
    ready_timeout = self._manifest.options.cancellation_ready_timeout
    canceller = skill_canceller.SkillCancellationManager(
        ready_timeout=ready_timeout.ToTimedelta().total_seconds(),
    )

    def cancel() -> None:
      canceller.wait_for_ready()
      if not search_started.wait(timeout=5.0):
        logging.error("Timed out waiting for search action to start.")
      canceller.cancel()

    cancel_thread = threading.Thread(target=cancel, daemon=True)
    cancel_thread.start()

    with self.assertRaises(skill_interface.SkillCancelledError):
      self._execute_skill(params, session_behavior, canceller)
    cancel_thread.join()
    self.assertTrue(search_started.is_set())

  def test_push_latch_detection_works(
      self,
  ):
    params = self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

    session_behavior = (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_search_action(params)
        .with_push_action(
            params,
            {
                trajectory_admittance_utils.StateVariables.DISTANCE_TRAVELED: (
                    0.9 * params.push_peg.peg_z_displacement
                ),
                trajectory_admittance_utils.StateVariables.MAX_DISPLACEMENT_IN_WINDOW: (
                    0.9 * params.push_peg.latch_detection.bounded_displacement
                ),
                trajectory_admittance_utils.StateVariables.SENSED_FORCE: (
                    1.1 * params.push_peg.push_force
                ),
            },
        )
        .with_stop_action()
        .build()
    )

    self._execute_skill(params, session_behavior)

  def _get_footprint(
      self,
      params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      part_configs: Sequence[types_pb2.PartConfig] | None = None,
      include_robot: bool = True,
  ) -> footprint_pb2.Footprint:
    request_params = copy.deepcopy(params)
    if include_robot:
      icon = icon_fake.IconFake()
      icon_port = icon.start(
          part_configs=(
              _build_part_configs() if part_configs is None else part_configs
          )
      )
      request_params.robot.CopyFrom(_make_icon_resolved_dependency(icon_port))
    request = skill_test_utils.make_test_get_footprint_request(
        params=request_params,
    )
    footprint_context = skill_test_utils.make_test_get_footprint_context(
        object_world=self._world,
    )
    return insert_with_pattern_search.InsertWithPatternSearch().get_footprint(
        request, footprint_context
    )

  def _default_params(
      self,
  ) -> insert_with_pattern_search_pb2.InsertWithPatternSearchParams:
    return self._merge_default_params(
        insert_with_pattern_search_pb2.InsertWithPatternSearchParams()
    )

  def _default_behavior_with_stop_status(
      self,
      params: insert_with_pattern_search_pb2.InsertWithPatternSearchParams,
      ft_part_name: str = _FT_SENSOR_PART_NAME,
  ) -> icon_fake.SessionBehavior:
    skill_params = self._get_default_parameters()
    skill_params.MergeFrom(params)
    return (
        DefaultBehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(skill_params)
        .with_search_action(skill_params)
        .with_push_action(skill_params)
        .with_stop_action(ft_part_name=ft_part_name)
        .build()
    )

  def _assert_stop_wrench_set_for_part(
      self, client: icon_api.Client, ft_part_name: str
  ) -> None:
    compare.assertProto2Equal(
        self,
        client.get_status().part_status[ft_part_name].wrench_at_tip,
        _STOP_WRENCH_AT_TIP,
    )

  def test_manifest_has_no_required_equipment(self):
    self.assertEmpty(self._manifest.dependencies.required_equipment)

  def test_footprint_locks_robot(self):
    footprint = self._get_footprint(self._default_params())

    self.assertFalse(footprint.lock_the_universe)
    self.assertEqual(
        footprint.object_reservation[0].type,
        footprint_pb2.ObjectWorldReservation.WRITE,
    )
    self.assertEqual(
        footprint.object_reservation[0].object.object_name,
        object_world_ids.WorldObjectName(_ROBOT_NAME),
    )

  def test_footprint_with_explicit_arm_part_does_not_connect_to_icon(self):
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference())

    with mock.patch.object(
        resolved_dependency_utils,
        "connect_to_icon_resolved_dependency",
        autospec=True,
    ) as mock_connect:
      footprint = self._get_footprint(params, include_robot=False)

    mock_connect.assert_not_called()
    self.assertLen(footprint.object_reservation, 1)
    self.assertEqual(
        footprint.object_reservation[0].type,
        footprint_pb2.ObjectWorldReservation.WRITE,
    )
    self.assertEqual(
        footprint.object_reservation[0].object.object_name,
        object_world_ids.WorldObjectName(_ROBOT_NAME),
    )

  def test_footprint_with_empty_arm_part_falls_back_to_icon(self):
    params = self._default_params()
    params.arm_part.CopyFrom(object_world_refs_pb2.ObjectReference())

    footprint = self._get_footprint(params)

    self.assertLen(footprint.object_reservation, 1)
    self.assertEqual(
        footprint.object_reservation[0].object.object_name,
        object_world_ids.WorldObjectName(_ROBOT_NAME),
    )

  def test_footprint_with_explicit_arm_part_does_not_validate_against_icon(
      self,
  ):
    # `get_footprint` does not connect to ICON if `arm_part` is set, so it
    # reserves `arm_part` even if it is not an arm part of `robot`. `execute`
    # then fails before any motion
    # (see test_execute_fails_when_arm_part_does_not_match_any_position_part).
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference())

    footprint = self._get_footprint(
        params,
        part_configs=_build_part_configs(
            arm_hardware_resource_name=_OTHER_ROBOT_NAME
        ),
    )

    self.assertLen(footprint.object_reservation, 1)
    self.assertEqual(
        footprint.object_reservation[0].object.object_name,
        object_world_ids.WorldObjectName(_ROBOT_NAME),
    )

  def test_footprint_fails_when_explicit_arm_part_not_in_world(self):
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference("nonexistent_robot"))

    with self.assertRaises(grpc.RpcError) as context:
      self._get_footprint(params, include_robot=False)
    self.assertEqual(context.exception.code(), grpc.StatusCode.NOT_FOUND)

  def test_footprint_fails_when_explicit_arm_part_is_not_kinematic(self):
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference("root"))

    with self.assertRaises(ValueError):
      self._get_footprint(params, include_robot=False)

  def test_footprint_fails_when_robot_dependency_missing(self):
    with self.assertRaises(KeyError):
      self._get_footprint(self._default_params(), include_robot=False)

  def test_footprint_fails_when_multiple_arm_parts_and_arm_part_omitted(self):
    with self.assertRaisesRegex(
        ValueError,
        "No arm part object reference was given, and the given ICON instance"
        " has multiple",
    ):
      self._get_footprint(
          self._default_params(),
          part_configs=_build_part_configs(multi_arm=True),
      )

  def test_execute_fails_when_robot_dependency_missing(self):
    params = self._default_params()

    with self.assertRaises(KeyError):
      self._execute_skill(
          params, self.create_default_behaviour(params), include_robot=False
      )

  def test_execute_succeeds_with_single_parts_and_parts_omitted(self):
    params = self._default_params()
    self.assertFalse(params.HasField("arm_part"))
    self.assertFalse(params.force_torque_sensor_part)

    client = self._execute_skill(
        params, self._default_behavior_with_stop_status(params)
    )

    self._assert_stop_wrench_set_for_part(client, _FT_SENSOR_PART_NAME)

  def test_execute_fails_when_multiple_arm_parts_and_arm_part_omitted(self):
    params = self._default_params()

    with self.assertRaisesRegex(
        ValueError,
        "No arm part object reference was given, and the given ICON instance"
        " has multiple",
    ):
      self._execute_skill(
          params,
          self.create_default_behaviour(params),
          part_configs=_build_part_configs(multi_arm=True),
      )

  def test_execute_succeeds_with_multiple_arm_parts_and_explicit_arm_part(
      self,
  ):
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference())

    client = self._execute_skill(
        params,
        self._default_behavior_with_stop_status(params),
        part_configs=_build_part_configs(multi_arm=True),
    )

    self._assert_stop_wrench_set_for_part(client, _FT_SENSOR_PART_NAME)

  def test_execute_fails_when_arm_part_does_not_match_any_position_part(self):
    params = self._default_params()
    params.arm_part.CopyFrom(_robot_object_reference())

    with self.assertRaisesRegex(
        ValueError,
        "Could not find a position part corresponding to object with name"
        f" '{_ROBOT_NAME}'",
    ):
      self._execute_skill(
          params,
          self.create_default_behaviour(params),
          part_configs=_build_part_configs(
              arm_hardware_resource_name=_OTHER_ROBOT_NAME
          ),
      )

  def test_execute_fails_when_multiple_ft_parts_and_ft_part_omitted(self):
    params = self._default_params()

    with self.assertRaisesRegex(
        ValueError,
        "The given ICON instance has multiple force-torque sensor parts",
    ):
      self._execute_skill(
          params,
          self.create_default_behaviour(params),
          part_configs=_build_part_configs(multi_ft_sensor=True),
      )

  def test_execute_succeeds_with_multiple_ft_parts_and_explicit_ft_part(self):
    params = self._default_params()
    params.force_torque_sensor_part = _SECOND_FT_SENSOR_PART_NAME

    client = self._execute_skill(
        params,
        self._default_behavior_with_stop_status(
            params, ft_part_name=_SECOND_FT_SENSOR_PART_NAME
        ),
        part_configs=_build_part_configs(multi_ft_sensor=True),
    )

    self._assert_stop_wrench_set_for_part(client, _SECOND_FT_SENSOR_PART_NAME)

  def test_execute_uses_explicit_ft_part_regardless_of_part_type(self):
    params = self._default_params()
    params.force_torque_sensor_part = _FT_SENSOR_PART_NAME

    client = self._execute_skill(
        params,
        self._default_behavior_with_stop_status(params),
        part_configs=_build_part_configs(
            ft_part_type_name="SomeOtherForceTorqueSensorPart"
        ),
    )

    self._assert_stop_wrench_set_for_part(client, _FT_SENSOR_PART_NAME)

  def test_execute_fails_when_icon_has_no_ft_parts_and_ft_part_omitted(self):
    params = self._default_params()

    with self.assertRaisesRegex(
        ValueError,
        "The given ICON instance does not have any force-torque sensor parts",
    ):
      self._execute_skill(
          params,
          self.create_default_behaviour(params),
          part_configs=_build_part_configs(
              ft_part_type_name="SomeOtherForceTorqueSensorPart"
          ),
      )

  def test_execute_fails_when_explicit_ft_part_does_not_exist(self):
    params = self._default_params()
    params.force_torque_sensor_part = "nonexistent_ftsensor"

    with self.assertRaisesRegex(
        ValueError, "Could not find a part with name 'nonexistent_ftsensor'"
    ):
      self._execute_skill(params, self.create_default_behaviour(params))

  def test_execute_fails_when_ft_part_has_no_force_control_settings(self):
    params = self._default_params()

    with self.assertRaisesRegex(
        ValueError,
        "The HalForceTorqueSensorPartConfig of part"
        f" '{_FT_SENSOR_PART_NAME}' does not set force_control_settings",
    ):
      self._execute_skill(
          params,
          self.create_default_behaviour(params),
          part_configs=_build_part_configs(
              include_force_control_settings=False
          ),
      )


if __name__ == "__main__":
  absltest.main()
