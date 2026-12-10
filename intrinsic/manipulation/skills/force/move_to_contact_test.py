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
import threading
import time
from unittest import mock

from absl.testing import absltest
from absl.testing import parameterized
from google.protobuf import any_pb2
import grpc
import numpy as np
from python.runfiles import runfiles

from intrinsic.assets.proto.v1 import grpc_connection_pb2
from intrinsic.assets.proto.v1 import resolved_dependency_pb2
from intrinsic.icon.actions import cartesian_admittance_action_pb2
from intrinsic.icon.actions import cartesian_admittance_utils
from intrinsic.icon.actions import force_primitive_pb2
from intrinsic.icon.actions import stop_utils
from intrinsic.icon.actions import tare_force_torque_sensor_pb2
from intrinsic.icon.control.parts.hal.force_torque_sensor_part import hal_force_torque_sensor_part_config_pb2
from intrinsic.icon.control.primitives.force_control.proto import controller_params_pb2
from intrinsic.icon.equipment import force_control_settings_pb2
from intrinsic.icon.equipment import resolved_dependency_utils
from intrinsic.icon.proto import cart_space_pb2
from intrinsic.icon.proto import part_status_pb2
from intrinsic.icon.proto import streaming_output_pb2
from intrinsic.icon.proto.v1 import service_pb2
from intrinsic.icon.proto.v1 import types_pb2
from intrinsic.icon.python import icon_api
from intrinsic.icon.python import icon_logging
from intrinsic.icon.python.testing import channel_fake
from intrinsic.icon.python.testing import icon_fake
from intrinsic.kinematics.types import joint_limits_pb2
from intrinsic.logging.proto import log_item_pb2
from intrinsic.manipulation.skills.force import contact_stiffness_pb2
from intrinsic.manipulation.skills.force import move_to_contact
from intrinsic.manipulation.skills.force import move_to_contact_pb2
from intrinsic.math.proto import vector3_pb2
from intrinsic.math.python import data_types
from intrinsic.math.python import proto_conversion
from intrinsic.motion_planning import motion_planner_client
from intrinsic.platform.pubsub.python import pubsub
from intrinsic.skills.proto import footprint_pb2
from intrinsic.skills.python import skill_canceller
from intrinsic.skills.python import skill_interface
from intrinsic.skills.testing import skill_test_utils
from intrinsic.solutions.testing import compare
from intrinsic.util.grpc import connection
from intrinsic.util.status import status_exception
from intrinsic.util.status import status_matcher
from intrinsic.world.proto import object_world_refs_pb2
from intrinsic.world.proto import object_world_service_pb2_grpc
from intrinsic.world.python import object_world_client
from intrinsic.world.python import object_world_ids
from intrinsic.world.python.testing import fake_world_service

_WORLD_ID = "my_world"
_POSITION_PART_NAME = channel_fake.ARM_PART_NAME
_SECOND_POSITION_PART_NAME = "robot_arm_2"
_FT_SENSOR_PART_NAME = channel_fake.FORCE_TORQUE_SENSOR_PART_NAME
_SECOND_FT_SENSOR_PART_NAME = "ftsensor_2"
_ROBOT_NAME = "my_robot"
_OTHER_ROBOT_NAME = "other_robot"
_TRANSLATIONAL_DOF = 3
_NUM_JOINTS = 6

PUBLISH_STEP = 0.001


_CARTESIAN_LIMITS = cart_space_pb2.CartesianLimits(
    min_translational_position=[-1.0] * _TRANSLATIONAL_DOF,
    max_translational_position=[1.0] * _TRANSLATIONAL_DOF,
    min_translational_velocity=[-0.1] * _TRANSLATIONAL_DOF,
    max_translational_velocity=[0.1] * _TRANSLATIONAL_DOF,
    min_translational_acceleration=[-10.0] * _TRANSLATIONAL_DOF,
    max_translational_acceleration=[10.0] * _TRANSLATIONAL_DOF,
    min_translational_jerk=[-100.0] * _TRANSLATIONAL_DOF,
    max_translational_jerk=[100.0] * _TRANSLATIONAL_DOF,
    max_rotational_velocity=1.0,
    max_rotational_acceleration=5.0,
)

_JOINT_LIMITS = joint_limits_pb2.JointLimitsUpdate(
    min_position=joint_limits_pb2.RepeatedDouble(values=[-0.5] * _NUM_JOINTS),
    max_position=joint_limits_pb2.RepeatedDouble(values=[0.5] * _NUM_JOINTS),
    max_velocity=joint_limits_pb2.RepeatedDouble(values=[3.0] * _NUM_JOINTS),
    max_acceleration=joint_limits_pb2.RepeatedDouble(
        values=[10.0] * _NUM_JOINTS
    ),
    max_jerk=joint_limits_pb2.RepeatedDouble(values=[13.0] * _NUM_JOINTS),
    max_effort=joint_limits_pb2.RepeatedDouble(values=[15.0] * _NUM_JOINTS),
)

_FORCE_CONTROL_SETTINGS = force_control_settings_pb2.ForceControlSettings(
    excessive_force_threshold=55.0,
    excessive_torque_threshold=11.0,
    virtual_translational_inertia=1.0,
    virtual_rotational_inertia=1.0,
    sensed_wrench_deadband=cart_space_pb2.Wrench(x=1.5, y=1.5, z=1.5),
)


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


def _build_streaming_output(
    force: float,
) -> log_item_pb2.LogItem:
  output = streaming_output_pb2.StreamingOutputWithMetadata()
  payload = cartesian_admittance_action_pb2.CartesianAdmittanceStatus(
      sensed_force_magnitude=force,
  )
  output.output.payload.Pack(payload)

  item = log_item_pb2.LogItem()
  item.payload.any.Pack(output)
  return item


class BehaviorBuilder:
  """This builder creates a ICON fake session behavior for move_to_contact.

  The action parameters are checked to match the expected bahavior in
  move_to_contact.
  """

  def __init__(self, test_case: absltest.TestCase):
    self._session_behavior = icon_fake.SessionBehavior()
    self._test_case = test_case

  def with_tare_action(self) -> "BehaviorBuilder":
    def check_tare_arguments(any_params: any_pb2.Any):
      params = tare_force_torque_sensor_pb2.TareForceTorqueSensorParams()
      self._test_case.assertTrue(any_params.Unpack(params))

    self._session_behavior.expect_action(
        move_to_contact.ActionId.TARE,
        icon_fake.ActionBehavior(
            report_state_variables=[{"intrinsic.is_done": True}],
            parameter_checker=check_tare_arguments,
        ),
    )
    return self

  def _check_contact_arguments(
      self,
      skill_params: move_to_contact_pb2.MoveToContactParams,
      any_params: any_pb2.Any,
  ):
    action_params = force_primitive_pb2.ForcePrimitiveFixedParams()
    self._test_case.assertTrue(
        any_params.Unpack(action_params),
        msg="Failed to unpack parameters",
    )

    self._test_case.assertEqual(
        proto_conversion.pose_from_proto(
            action_params.task_params.robot_tip_t_robot_tool
        ),
        data_types.Pose3.identity(),
    )
    self._test_case.assertEqual(
        proto_conversion.pose_from_proto(
            action_params.task_params.robot_base_t_task
        ),
        data_types.Pose3.identity(),
    )
    constact_stiffness = contact_stiffness_pb2.ContactStiffnessParams()
    if skill_params.HasField("default_contact_stiffness"):
      constact_stiffness.default_contact_stiffness = (
          skill_params.default_contact_stiffness
      )
    else:
      constact_stiffness.mechanical_stiffness_at_contact = (
          skill_params.mechanical_stiffness_at_contact
      )
    compare.assertProto2Equal(
        self._test_case,
        action_params.task_params.environment_stiffness,
        constact_stiffness,
    )

    compare.assertProto2Equal(
        self._test_case,
        action_params.force_control_settings,
        _FORCE_CONTROL_SETTINGS,
    )

    expected_controller_params = controller_params_pb2.ControllerParams(
        translational_stiffness_orthogonal_to_direction=skill_params.tool_translational_stiffness_in_nullspace,
        rotational_stiffness_orthogonal_to_direction=skill_params.tool_rotational_stiffness_in_nullspace,
    )
    if skill_params.HasField("no_translational_compliance"):
      expected_controller_params.no_translational_compliance.CopyFrom(
          controller_params_pb2.ControllerParams.NotCompliant()
      )
    if skill_params.HasField("no_rotational_compliance"):
      expected_controller_params.no_rotational_compliance.CopyFrom(
          controller_params_pb2.ControllerParams.NotCompliant()
      )

    got_make_contact = action_params.force_primitive.make_contact
    self._test_case.assertEqual(
        got_make_contact.max_contact_force,
        skill_params.contact_force,
    )
    self._test_case.assertEqual(
        got_make_contact.controller_params,
        expected_controller_params,
    )
    np.testing.assert_array_almost_equal(
        proto_conversion.ndarray_from_vector3_proto(
            got_make_contact.motion_direction.vector
        ),
        np.array([0.0, 1.0, 0.0]),
    )

  def with_approach_action(
      self,
      skill_params: move_to_contact_pb2.MoveToContactParams,
      report_state_variables: Mapping[str, bool | float] | None = None,
      skip_parameter_checker: bool = False,
  ) -> "BehaviorBuilder":

    if report_state_variables is None:
      state_variables = [{
          cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
              2.0 * move_to_contact.MIN_APPROACH_TIME_S
          ),
          cartesian_admittance_utils.StateVariables.SENSED_FORCE: (
              skill_params.contact_force
          ),
      }]
    else:
      state_variables = [report_state_variables]

    def check_contact_arguments(any_params: any_pb2.Any):
      return self._check_contact_arguments(skill_params, any_params)

    parameter_checker = (
        None if skip_parameter_checker else check_contact_arguments
    )

    self._session_behavior.expect_action(
        move_to_contact.ActionId.APPROACH,
        icon_fake.ActionBehavior(
            report_state_variables=state_variables,
            parameter_checker=parameter_checker,
        ),
    )

    return self

  def with_stabilize_action(
      self,
      skill_params: move_to_contact_pb2.MoveToContactParams,
      report_state_variables: Mapping[str, bool | float] | None = None,
      skip_parameter_checker: bool = False,
      on_start: Callable[[], None] | None = None,
  ) -> "BehaviorBuilder":

    if report_state_variables is None:
      state_variables = [{
          cartesian_admittance_utils.StateVariables.SENSED_FORCE: (
              skill_params.contact_force
          ),
          cartesian_admittance_utils.StateVariables.IS_SETTLED: True,
      }]
    else:
      state_variables = [report_state_variables]

    def check_contact_arguments(any_params: any_pb2.Any):
      return self._check_contact_arguments(skill_params, any_params)

    parameter_checker = (
        None if skip_parameter_checker else check_contact_arguments
    )

    self._session_behavior.expect_action(
        move_to_contact.ActionId.STABILIZE,
        icon_fake.ActionBehavior(
            report_state_variables=state_variables,
            parameter_checker=parameter_checker,
            on_start=on_start,
        ),
    )

    return self

  def with_stop_action(
      self,
      stop_contact_force: float,
      ft_part_name: str = _FT_SENSOR_PART_NAME,
  ) -> "BehaviorBuilder":
    def check_stop_arguments(any_params: any_pb2.Any):
      self._test_case.assertEqual(any_params, any_pb2.Any())

    self._session_behavior.expect_action(
        move_to_contact.ActionId.JOINT_STOP,
        icon_fake.ActionBehavior(
            report_state_variables=[{
                stop_utils.StateVariables.IS_SETTLED: True,
                "intrinsic.is_done": True,
            }],
            parameter_checker=check_stop_arguments,
            set_robot_status=service_pb2.GetStatusResponse(
                part_status={
                    ft_part_name: part_status_pb2.PartStatus(
                        wrench_at_tip=cart_space_pb2.Wrench(
                            y=stop_contact_force
                        )
                    )
                }
            ),
        ),
    )

    return self

  def build(self) -> icon_fake.SessionBehavior:
    return self._session_behavior


class MoveToContactExecuteTest(parameterized.TestCase):

  @classmethod
  def setUpClass(cls):
    super().setUpClass()

  def setUp(self):
    super().setUp()

    manifest_path = runfiles.Create().Rlocation(
        "intrinsic-core/intrinsic/manipulation/skills/force/move_to_contact_manifest.pbbin"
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
    self._world.update_joint_application_limits(robot, _JOINT_LIMITS)
    self._world.update_kinematic_object_cartesian_limits(
        robot, _CARTESIAN_LIMITS
    )
    self._icon = icon_fake.IconFake()

    self._pubsub = pubsub.PubSub()

    self._approach_publisher = self._pubsub.CreatePublisher(
        icon_logging.action_topic_name(
            "fake_icon_server", move_to_contact.ActionId.APPROACH
        )
    )

    self._stabilize_publisher = self._pubsub.CreatePublisher(
        icon_logging.action_topic_name(
            "fake_icon_server", move_to_contact.ActionId.STABILIZE
        )
    )

  def _create_initial_world(self) -> None:
    filename = runfiles.Create().Rlocation(
        "intrinsic-core/intrinsic/skills/apps/test_data/ur5e_world.gzf"
    )
    self._world_service.add_world_from_file(_WORLD_ID, filename)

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
        motion_planner=motion_planner_client.MotionPlannerClient(
            world_id=_WORLD_ID, stub=self._motion_planner_stub
        ),
    )

  def _get_default_parameters(self) -> move_to_contact_pb2.MoveToContactParams:
    default_params = self._manifest.parameter.default_value
    params = move_to_contact_pb2.MoveToContactParams()
    default_params.Unpack(params)
    return params

  def _build_params(
      self, world: object_world_client.ObjectWorldClient
  ) -> move_to_contact_pb2.MoveToContactParams:
    params = self._get_default_parameters()
    params.tool.CopyFrom(
        world.get_transform_node(
            world.get_object(object_world_ids.WorldObjectName(_ROBOT_NAME))
            .get_frame(object_world_ids.FrameName("flange"))
            .id
        ).transform_node_reference
    )
    return params

  def _publish_approach_output(self, force: float):
    self._approach_publisher.Publish(_build_streaming_output(force))

  def _publish_stabilize_output(self, force: float):
    self._stabilize_publisher.Publish(_build_streaming_output(force))

  def _run_skill(
      self,
      params: move_to_contact_pb2.MoveToContactParams,
      session_behavior: icon_fake.SessionBehavior,
      part_configs: Sequence[types_pb2.PartConfig] | None = None,
      include_robot: bool = True,
  ) -> icon_api.Client:
    """Executes the move_to_contact skill.

    Args:
      params: The skill parameter. `robot` is set to point at the fake ICON
        server if `include_robot` is True.
      session_behavior: The expected ICOn session behavior.
      part_configs: The part configs of the fake ICON server. Defaults to
        `_build_part_configs()`.
      include_robot: Whether to set the `robot` dependency in `params`.

    Returns:
      An ICON client.
    """
    self._icon.expect_session(session_behavior)
    icon_port = self._icon.start(
        part_configs=(
            _build_part_configs() if part_configs is None else part_configs
        )
    )

    client = icon_api.Client.connect_with_params(
        connection.ConnectionParams.local_port(icon_port)
    )
    client.enable()

    request_params = copy.deepcopy(params)
    if include_robot:
      request_params.robot.CopyFrom(_make_icon_resolved_dependency(icon_port))

    move_to_contact.MoveToContact().execute(
        skill_test_utils.make_test_execute_request(params=request_params),
        self._build_execute_context(),
    )

    return client

  def test_skill_name_matches_expected_value(self):
    self.assertEqual(self._manifest.id.name, "move_to_contact")

  def test_manifest_has_no_required_equipment(self):
    self.assertEmpty(self._manifest.dependencies.required_equipment)

  def test_valid_params_calls_icon_with_expected_arguments(self):
    params = self._build_params(self._world)

    session_behavior = (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(params)
        .with_stop_action(params.contact_force)
        .build()
    )

    client = self._run_skill(params, session_behavior)

    status = client.get_status()
    self.assertAlmostEqual(
        status.part_status[_FT_SENSOR_PART_NAME].wrench_at_tip.y,
        params.contact_force,
    )

  def _default_behaviour(
      self,
      params: move_to_contact_pb2.MoveToContactParams,
      stop_contact_force: float = 0.0,
  ) -> icon_fake.SessionBehavior:
    """This session behavior passes for valid params."""
    return (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(params)
        .with_stop_action(stop_contact_force)
        .build()
    )

  @parameterized.named_parameters(
      dict(
          testcase_name="default_params",
          test_params=move_to_contact_pb2.MoveToContactParams(),
      ),
      dict(
          testcase_name="custom_force",
          test_params=move_to_contact_pb2.MoveToContactParams(
              contact_force=15.0
          ),
      ),
      dict(
          testcase_name="custom_timeout",
          test_params=move_to_contact_pb2.MoveToContactParams(timeout_sec=23.0),
      ),
      dict(
          testcase_name="custom_tool_translational_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              tool_translational_stiffness_in_nullspace=150.0
          ),
      ),
      dict(
          testcase_name="custom_tool_rotational_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              tool_rotational_stiffness_in_nullspace=1450.0,
          ),
      ),
      dict(
          testcase_name="custom_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              mechanical_stiffness_at_contact=2376.0,
          ),
      ),
      dict(
          testcase_name="low_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_LOW
              ),
          ),
      ),
      dict(
          testcase_name="medium_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
              ),
          ),
      ),
      dict(
          testcase_name="high_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH
              ),
          ),
      ),
      dict(
          testcase_name="custom_motion_direction",
          test_params=move_to_contact_pb2.MoveToContactParams(
              fixed_vector=move_to_contact_pb2.FixedVector(
                  direction=vector3_pb2.Vector3(x=1, y=2, z=3)
              )
          ),
      ),
      dict(
          testcase_name="custom_max_approach_velocity",
          test_params=move_to_contact_pb2.MoveToContactParams(
              max_approach_velocity=1.0
          ),
      ),
      dict(
          testcase_name="no_translational_compliance",
          test_params=move_to_contact_pb2.MoveToContactParams(
              no_translational_compliance=move_to_contact_pb2.MoveToContactParams.NotCompliant()
          ),
      ),
      dict(
          testcase_name="no_rotational_compliance",
          test_params=move_to_contact_pb2.MoveToContactParams(
              no_rotational_compliance=move_to_contact_pb2.MoveToContactParams.NotCompliant()
          ),
      ),
      dict(
          testcase_name="no_compliance",
          test_params=move_to_contact_pb2.MoveToContactParams(
              no_translational_compliance=move_to_contact_pb2.MoveToContactParams.NotCompliant(),
              no_rotational_compliance=move_to_contact_pb2.MoveToContactParams.NotCompliant(),
          ),
      ),
  )
  def test_valid_params_executes_successfully(
      self, test_params: move_to_contact_pb2.MoveToContactParams
  ):
    params = self._build_params(self._world)
    params.MergeFrom(test_params)

    session_behavior = (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params, skip_parameter_checker=True)
        .with_stabilize_action(params, skip_parameter_checker=True)
        .with_stop_action(params.contact_force)
        .build()
    )

    self._run_skill(params, session_behavior)

  @parameterized.named_parameters(
      dict(
          testcase_name="negative_force",
          test_params=move_to_contact_pb2.MoveToContactParams(
              contact_force=-1.0
          ),
          expected_error_regex=(
              "Parameter contact_force must be greater than 0."
          ),
      ),
      dict(
          testcase_name="force_too_high",
          test_params=move_to_contact_pb2.MoveToContactParams(
              contact_force=100.0
          ),
          expected_error_regex=(
              r"Parameter contact_force must be less than or equal to the"
              r" force_control_settings.excessive_force_threshold \(55.0\)"
              r" defined in the force-torque-sensor part config."
          ),
      ),
      dict(
          testcase_name="force_smaller_deadband",
          test_params=move_to_contact_pb2.MoveToContactParams(
              contact_force=2.0
          ),
          expected_error_regex=(
              r"Parameter contact_force must be greater than 2 \* norm of"
              r" force_control_settings.sensed_wrench_deadband\(3.0\)"
              r" defined in the force-torque-sensor part config."
          ),
      ),
      dict(
          testcase_name="negative_timeout",
          test_params=move_to_contact_pb2.MoveToContactParams(timeout_sec=-1.0),
          expected_error_regex="Parameter timeout_sec must be non-negative.",
      ),
  )
  def test_invalid_params_raises_error(
      self,
      test_params: move_to_contact_pb2.MoveToContactParams,
      expected_error_regex: str,
  ):
    params = self._build_params(self._world)
    params.MergeFrom(test_params)

    with self.assertRaisesWithPredicateMatch(
        skill_interface.SkillError,
        status_matcher.matches(user_message_regex=expected_error_regex),
    ):
      self._run_skill(params, self._default_behaviour(params))

  def test_missing_tool_raises_error(self):
    params = self._get_default_parameters()

    with self.assertRaisesWithPredicateMatch(
        skill_interface.SkillError,
        status_matcher.matches(user_message_regex="Parameter tool must be set"),
    ):
      self._run_skill(params, self._default_behaviour(params))

  def test_missing_motion_direction_raises_error(self):
    params = move_to_contact_pb2.MoveToContactParams(
        timeout_sec=10.0,
        tool_translational_stiffness_in_nullspace=300.0,
        tool_rotational_stiffness_in_nullspace=300.0,
        mechanical_stiffness_at_contact=8e4,
        contact_force=5.0,
        tool=self._world.get_transform_node(
            self._world.get_object(
                object_world_ids.WorldObjectName(_ROBOT_NAME)
            ).id
        ).transform_node_reference,
    )

    with self.assertRaisesWithPredicateMatch(
        status_exception.ExtendedStatusError,
        status_matcher.matches(
            code=10201,
            user_message="Parameter 'fixed_vector' or 'target' must be set.",
        ),
    ):
      self._run_skill(params, self._default_behaviour(params))

  def test_omitted_fixed_vector_direction_uses_default(self):
    params = self._build_params(self._world)
    params.fixed_vector.ClearField("direction")
    params.fixed_vector.reference.CopyFrom(params.tool)

    self.assertTrue(params.HasField("fixed_vector"))
    self.assertFalse(params.fixed_vector.HasField("direction"))

    self._run_skill(params, self._default_behaviour(params))

  def test_zero_fixed_vector_raises_error(self):
    params = move_to_contact_pb2.MoveToContactParams(
        timeout_sec=10.0,
        tool_translational_stiffness_in_nullspace=300.0,
        tool_rotational_stiffness_in_nullspace=300.0,
        mechanical_stiffness_at_contact=8e4,
        contact_force=5.0,
        tool=self._world.get_transform_node(
            self._world.get_object(
                object_world_ids.WorldObjectName(_ROBOT_NAME)
            ).id
        ).transform_node_reference,
        fixed_vector=move_to_contact_pb2.FixedVector(
            direction=vector3_pb2.Vector3(x=0.0, y=0.0, z=0.0)
        ),
    )

    with self.assertRaisesWithPredicateMatch(
        status_exception.ExtendedStatusError,
        status_matcher.matches(
            code=10201,
            user_message_regex=(
                "Norm of direction vector must be greater than 0"
            ),
        ),
    ):
      self._run_skill(params, self._default_behaviour(params))

  def _no_settling_behavior(
      self,
      params: move_to_contact_pb2.MoveToContactParams,
      on_stabilize_start: Callable[[], None] | None = None,
  ) -> icon_fake.SessionBehavior:
    """Builds a session behavior where the stabilize action never settles.

    Args:
      params: The skill parameters for `MoveToContact`.
      on_stabilize_start: Optional callback invoked when the stabilize action
        becomes active. If `None`, no callback is registered.

    Returns:
      The configured `icon_fake.SessionBehavior`.
    """
    return (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(
            params,
            report_state_variables={
                cartesian_admittance_utils.StateVariables.IS_SETTLED: False,
                cartesian_admittance_utils.StateVariables.SENSED_FORCE: 0.0,
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    0.0
                ),
            },
            on_start=on_stabilize_start,
        )
        .with_stop_action(0.0)
        .build()
    )

  def test_timeout_without_active_actions(self):
    params = self._build_params(self._world)
    params.timeout_sec = 1.0

    with self.assertRaisesWithPredicateMatch(
        status_exception.ExtendedStatusError,
        status_matcher.matches(
            code=10303,
            user_message="Move to contact timed out.",
        ),
    ):
      self._run_skill(params, self._no_settling_behavior(params))

  def test_timeout_in_approach_without_force_fails(self):
    params = self._build_params(self._world)
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_approach_output(force=0.001)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    with self.assertRaisesWithPredicateMatch(
        status_exception.ExtendedStatusError,
        status_matcher.matches(
            code=10302,
            user_message=(
                "Approach action timed out without making contact. Force is"
                " 0.001 N."
            ),
        ),
    ):
      self._run_skill(params, self._no_settling_behavior(params))
    publish_thread.join()

  def test_timeout_in_approach_with_force_succeeds(self):
    params = self._build_params(self._world)
    params.contact_force = 5.0
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_approach_output(force=5.0)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    self._run_skill(params, self._no_settling_behavior(params))

    publish_thread.join()

  def test_timeout_in_stabilize_without_force_fails(self):
    params = self._build_params(self._world)
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_stabilize_output(force=0.002)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    with self.assertRaisesWithPredicateMatch(
        status_exception.ExtendedStatusError,
        status_matcher.matches(
            code=10301,
            user_message=(
                "Stabilize action timed out without making contact. Force is"
                " 0.002 N."
            ),
        ),
    ):
      self._run_skill(params, self._no_settling_behavior(params))
    publish_thread.join()

  def test_timeout_in_stabilize_with_force_succeeds(self):
    params = self._build_params(self._world)
    params.contact_force = 5.0
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_stabilize_output(force=5.0)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    self._run_skill(params, self._no_settling_behavior(params))

    publish_thread.join()

  def test_settling_timeout_in_stabilize_with_force_succeeds(self):
    params = self._build_params(self._world)
    params.contact_force = 5.0
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_stabilize_output(force=5.0)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    session_behavior = (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(
            params,
            report_state_variables={
                cartesian_admittance_utils.StateVariables.IS_SETTLED: False,
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    3.0
                ),
            },
        )
        .with_stop_action(5.0)
        .build()
    )

    self._run_skill(
        params,
        session_behavior,
    )

    publish_thread.join()

  def test_settling_timeout_in_stabilize_without_force_fails(self):
    params = self._build_params(self._world)
    params.timeout_sec = 1.0

    def publish() -> None:
      for _ in np.arange(0.0, params.timeout_sec, PUBLISH_STEP):
        self._publish_stabilize_output(force=0.004)
        time.sleep(PUBLISH_STEP)

    publish_thread = threading.Thread(target=publish, daemon=True)
    publish_thread.start()

    session_behavior = (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(
            params,
            report_state_variables={
                cartesian_admittance_utils.StateVariables.IS_SETTLED: False,
                cartesian_admittance_utils.StateVariables.ELAPSED_TIME_SECONDS: (
                    3.0
                ),
            },
        )
        .with_stop_action(0.0)
        .build()
    )

    with self.assertRaisesWithPredicateMatch(
        skill_interface.SkillError,
        status_matcher.matches(
            code=10301,
            user_message=(
                "Stabilize action timed out without making contact. Force is"
                " 0.004 N."
            ),
        ),
    ):
      self._run_skill(
          params,
          session_behavior,
      )

    publish_thread.join()

  def test_can_be_cancelled(self):
    params = self._build_params(self._world)
    params.timeout_sec = 2.0

    stabilize_started = threading.Event()
    session_behavior = self._no_settling_behavior(
        params, on_stabilize_start=stabilize_started.set
    )

    icon = icon_fake.IconFake()
    icon.expect_session(session_behavior)
    icon_port = icon.start(part_configs=_build_part_configs())

    client = icon_api.Client.connect_with_params(
        connection.ConnectionParams.local_port(icon_port)
    )
    client.enable()

    params.robot.CopyFrom(_make_icon_resolved_dependency(icon_port))
    canceller = skill_canceller.SkillCancellationManager(
        ready_timeout=params.timeout_sec
    )
    context = self._build_execute_context(canceller=canceller)

    def cancel() -> None:
      canceller.wait_for_ready()
      self.assertTrue(stabilize_started.wait(timeout=params.timeout_sec))
      canceller.cancel()

    cancel_thread = threading.Thread(target=cancel, daemon=True)
    cancel_thread.start()

    with self.assertRaises(skill_interface.SkillCancelledError):
      move_to_contact.MoveToContact().execute(
          skill_test_utils.make_test_execute_request(params=params),
          context,
      )
    cancel_thread.join()

  def test_execution_has_not_reached_force_raises_error(self):
    params = self._build_params(self._world)
    params.contact_force = 5.0

    with self.assertLogs() as logs:
      self._run_skill(
          params, self._default_behaviour(params, stop_contact_force=1.0)
      )

      expected_msg = (
          "WARNING:root:Contact was lost in the stop phase, contact force of"
          " 1.0 N is lower than the projected wrench deadband of 1.5 N."
      )
      self.assertIn(expected_msg, logs.output)

  def test_preview_succeeds(self):
    skill = move_to_contact.MoveToContact()

    object_world = object_world_client.ObjectWorldClient(
        _WORLD_ID, self._object_world_stub
    )
    params = self._build_params(self._world)

    skill.preview(
        request=skill_test_utils.make_test_preview_request(params=params),
        context=skill_test_utils.make_test_preview_context(
            object_world=object_world,
            motion_planner=motion_planner_client.MotionPlannerClient(
                world_id=_WORLD_ID, stub=self._motion_planner_stub
            ),
        ),
    )

  @parameterized.named_parameters(
      dict(
          testcase_name="default_params",
          test_params=move_to_contact_pb2.MoveToContactParams(),
      ),
      dict(
          testcase_name="low_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_LOW
              ),
          ),
      ),
      dict(
          testcase_name="medium_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
              ),
          ),
      ),
      dict(
          testcase_name="high_contact_stiffness",
          test_params=move_to_contact_pb2.MoveToContactParams(
              default_contact_stiffness=(
                  contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH
              ),
          ),
      ),
  )
  def test_default_stiffness_is_correct(
      self,
      test_params: move_to_contact_pb2.MoveToContactParams,
  ):
    params = self._build_params(self._world)
    params.MergeFrom(test_params)

    session_behavior = (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(params)
        .with_stop_action(params.contact_force)
        .build()
    )

    self._run_skill(params, session_behavior)

  def _get_footprint(
      self,
      params: move_to_contact_pb2.MoveToContactParams,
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
    return move_to_contact.MoveToContact().get_footprint(
        request, footprint_context
    )

  def test_footprint_locks_robot(self):
    footprint = self._get_footprint(self._build_params(self._world))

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
    params = self._build_params(self._world)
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
    params = self._build_params(self._world)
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
    params = self._build_params(self._world)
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
    params = self._build_params(self._world)
    params.arm_part.CopyFrom(_robot_object_reference("nonexistent_robot"))

    with self.assertRaises(grpc.RpcError) as context:
      self._get_footprint(params, include_robot=False)
    self.assertEqual(context.exception.code(), grpc.StatusCode.NOT_FOUND)

  def test_footprint_fails_when_explicit_arm_part_is_not_kinematic(self):
    params = self._build_params(self._world)
    params.arm_part.CopyFrom(_robot_object_reference("root"))

    with self.assertRaises(ValueError):
      self._get_footprint(params, include_robot=False)

  def test_footprint_fails_when_robot_dependency_missing(self):
    with self.assertRaises(KeyError):
      self._get_footprint(self._build_params(self._world), include_robot=False)

  def test_footprint_fails_when_multiple_arm_parts_and_arm_part_omitted(self):
    with self.assertRaisesRegex(
        ValueError,
        "No arm part object reference was given, and the given ICON instance"
        " has multiple",
    ):
      self._get_footprint(
          self._build_params(self._world),
          part_configs=_build_part_configs(multi_arm=True),
      )

  def _single_execution_behavior(
      self,
      params: move_to_contact_pb2.MoveToContactParams,
      ft_part_name: str = _FT_SENSOR_PART_NAME,
  ) -> icon_fake.SessionBehavior:
    return (
        BehaviorBuilder(self)
        .with_tare_action()
        .with_approach_action(params)
        .with_stabilize_action(params)
        .with_stop_action(params.contact_force, ft_part_name=ft_part_name)
        .build()
    )

  def test_execute_fails_when_robot_dependency_missing(self):
    params = self._build_params(self._world)

    with self.assertRaises(KeyError):
      self._run_skill(
          params, self._single_execution_behavior(params), include_robot=False
      )

  def test_execute_succeeds_with_single_parts_and_parts_omitted(self):
    params = self._build_params(self._world)
    self.assertFalse(params.HasField("arm_part"))
    self.assertFalse(params.force_torque_sensor_part)

    client = self._run_skill(params, self._single_execution_behavior(params))

    self.assertAlmostEqual(
        client.get_status().part_status[_FT_SENSOR_PART_NAME].wrench_at_tip.y,
        params.contact_force,
    )

  def test_execute_fails_when_multiple_arm_parts_and_arm_part_omitted(self):
    params = self._build_params(self._world)

    with self.assertRaisesRegex(
        ValueError,
        "No arm part object reference was given, and the given ICON instance"
        " has multiple",
    ):
      self._run_skill(
          params,
          self._single_execution_behavior(params),
          part_configs=_build_part_configs(multi_arm=True),
      )

  def test_execute_succeeds_with_multiple_arm_parts_and_explicit_arm_part(
      self,
  ):
    params = self._build_params(self._world)
    params.arm_part.CopyFrom(_robot_object_reference())

    client = self._run_skill(
        params,
        self._single_execution_behavior(params),
        part_configs=_build_part_configs(multi_arm=True),
    )

    self.assertAlmostEqual(
        client.get_status().part_status[_FT_SENSOR_PART_NAME].wrench_at_tip.y,
        params.contact_force,
    )

  def test_execute_fails_when_arm_part_does_not_match_any_position_part(self):
    params = self._build_params(self._world)
    params.arm_part.CopyFrom(_robot_object_reference())

    with self.assertRaisesRegex(
        ValueError,
        "Could not find a position part corresponding to object with name"
        f" '{_ROBOT_NAME}'",
    ):
      self._run_skill(
          params,
          self._single_execution_behavior(params),
          part_configs=_build_part_configs(
              arm_hardware_resource_name=_OTHER_ROBOT_NAME
          ),
      )

  def test_execute_fails_when_multiple_ft_parts_and_ft_part_omitted(self):
    params = self._build_params(self._world)

    with self.assertRaisesRegex(
        ValueError,
        "The given ICON instance has multiple force-torque sensor parts",
    ):
      self._run_skill(
          params,
          self._single_execution_behavior(params),
          part_configs=_build_part_configs(multi_ft_sensor=True),
      )

  def test_execute_succeeds_with_multiple_ft_parts_and_explicit_ft_part(self):
    params = self._build_params(self._world)
    params.force_torque_sensor_part = _SECOND_FT_SENSOR_PART_NAME

    client = self._run_skill(
        params,
        self._single_execution_behavior(
            params, ft_part_name=_SECOND_FT_SENSOR_PART_NAME
        ),
        part_configs=_build_part_configs(multi_ft_sensor=True),
    )

    self.assertAlmostEqual(
        client.get_status()
        .part_status[_SECOND_FT_SENSOR_PART_NAME]
        .wrench_at_tip.y,
        params.contact_force,
    )

  def test_execute_uses_explicit_ft_part_regardless_of_part_type(self):
    params = self._build_params(self._world)
    params.force_torque_sensor_part = _FT_SENSOR_PART_NAME

    client = self._run_skill(
        params,
        self._single_execution_behavior(params),
        part_configs=_build_part_configs(
            ft_part_type_name="SomeOtherForceTorqueSensorPart"
        ),
    )

    self.assertAlmostEqual(
        client.get_status().part_status[_FT_SENSOR_PART_NAME].wrench_at_tip.y,
        params.contact_force,
    )

  def test_execute_fails_when_icon_has_no_ft_parts_and_ft_part_omitted(self):
    params = self._build_params(self._world)

    with self.assertRaisesRegex(
        ValueError,
        "The given ICON instance does not have any force-torque sensor parts",
    ):
      self._run_skill(
          params,
          self._single_execution_behavior(params),
          part_configs=_build_part_configs(
              ft_part_type_name="SomeOtherForceTorqueSensorPart"
          ),
      )

  def test_execute_fails_when_explicit_ft_part_does_not_exist(self):
    params = self._build_params(self._world)
    params.force_torque_sensor_part = "nonexistent_ftsensor"

    with self.assertRaisesRegex(
        ValueError, "Could not find a part with name 'nonexistent_ftsensor'"
    ):
      self._run_skill(params, self._single_execution_behavior(params))

  def test_execute_fails_when_ft_part_has_no_force_control_settings(self):
    params = self._build_params(self._world)

    with self.assertRaisesRegex(
        ValueError,
        "The HalForceTorqueSensorPartConfig of part"
        f" '{_FT_SENSOR_PART_NAME}' does not set force_control_settings",
    ):
      self._run_skill(
          params,
          self._single_execution_behavior(params),
          part_configs=_build_part_configs(
              include_force_control_settings=False
          ),
      )


if __name__ == "__main__":
  absltest.main()
