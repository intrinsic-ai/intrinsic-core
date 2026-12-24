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

"""Convenience class for Camera use within skills."""

from __future__ import annotations

from collections.abc import Mapping
from collections.abc import Sequence
import dataclasses
import datetime
from typing import Optional
from typing import Union

from absl import logging
from google.protobuf import empty_pb2
import grpc
import numpy as np

from intrinsic.assets import interface_utils
from intrinsic.assets.dependencies import utils as asset_utils
from intrinsic.assets.proto.v1 import resolved_dependency_pb2
from intrinsic.logging.proto import context_pb2
from intrinsic.math.python import pose3
from intrinsic.perception.client.v1.python.camera import _camera_utils
from intrinsic.perception.client.v1.python.camera import camera_client
from intrinsic.perception.client.v1.python.camera import data_classes
from intrinsic.perception.proto.v1 import camera_config_pb2
from intrinsic.perception.proto.v1 import camera_config_service_pb2
from intrinsic.perception.proto.v1 import camera_config_service_pb2_grpc
from intrinsic.perception.proto.v1 import settings_pb2
from intrinsic.resources.proto import resource_handle_pb2
from intrinsic.skills.proto import equipment_pb2
from intrinsic.skills.python import skill_interface
from intrinsic.util.grpc import connection
from intrinsic.util.grpc import error_handling
from intrinsic.world.python import object_world_client
from intrinsic.world.python import object_world_resources


def make_camera_resource_selector() -> equipment_pb2.ResourceSelector:
  """Creates the default resource selector for a camera equipment slot.

  Used in a skill's `required_equipment` implementation.

  Returns:
    A resource selector that is valid for cameras.
  """
  return equipment_pb2.ResourceSelector(
      capability_names=[
          _camera_utils.CAMERA_RESOURCE_CAPABILITY,
      ]
  )


def _camera_config_service_interface_uri() -> str:
  """Returns the gRPC interface URI for the CameraConfigService."""
  return (
      f"{interface_utils.GRPC_URI_PREFIX}"
      f"{camera_config_service_pb2.DESCRIPTOR.services_by_name['CameraConfigService'].full_name}"
  )


@error_handling.retry_on_grpc_unavailable
def _get_camera_config(
    config_stub: camera_config_service_pb2_grpc.CameraConfigServiceStub,
) -> camera_config_pb2.CameraConfig:
  return config_stub.GetCameraConfig(
      camera_config_service_pb2.GetCameraConfigRequest()
  )


@dataclasses.dataclass(frozen=True)
class Sensor:
  """Pure, read-only view of a single sensor on a `Camera`, keyed by sensor ID.

  Attributes:
    id: Canonical sensor identifier.
    factory_info: Factory sensor information from `DescribeCamera`, or None if
      unavailable for this sensor.
    config: Configured sensor overrides from `Camera.config`, or None if not
      configured for this sensor.
  """

  id: int
  factory_info: data_classes.SensorInformation | None = None
  config: data_classes.SensorConfig | None = None

  @property
  def display_name(self) -> str | None:
    """Human-readable display name from factory info, if available."""
    return (
        self.factory_info.display_name
        if self.factory_info is not None
        else None
    )

  @property
  def dimensions(self) -> tuple[int, int] | None:
    """Sensor intrinsic dimensions (width, height) from factory info."""
    return (
        self.factory_info.dimensions if self.factory_info is not None else None
    )

  @property
  def camera_params(self) -> data_classes.CameraParams | None:
    """Sensor camera params, falling back to factory settings if missing."""
    if self.config is not None and self.config.camera_params is not None:
      return self.config.camera_params
    return (
        self.factory_info.factory_camera_params
        if self.factory_info is not None
        else None
    )

  @property
  def intrinsic_matrix(self) -> np.ndarray | None:
    """Sensor intrinsic matrix, falling back to factory settings if missing."""
    if self.config is not None and self.config.intrinsic_matrix is not None:
      return self.config.intrinsic_matrix
    return (
        self.factory_info.factory_intrinsic_matrix
        if self.factory_info is not None
        else None
    )

  @property
  def distortion_params(self) -> np.ndarray | None:
    """Sensor distortion params, falling back to factory settings if missing."""
    if self.config is not None and self.config.distortion_params is not None:
      return self.config.distortion_params
    return (
        self.factory_info.factory_distortion_params
        if self.factory_info is not None
        else None
    )

  @property
  def camera_t_sensor(self) -> pose3.Pose3 | None:
    """Sensor pose relative to the camera, falling back to factory settings."""
    if self.config is not None and self.config.camera_t_sensor is not None:
      return self.config.camera_t_sensor
    return (
        self.factory_info.camera_t_sensor
        if self.factory_info is not None
        else None
    )


class Camera:
  """Convenience class for Camera use within skills.

  This class provides a more pythonic interface than the `CameraClient` which
  wraps the gRPC calls for interacting with cameras.

  Typical usage example:

  - Add a camera slot to the skill, e.g.:
    ```
    @classmethod
    @overrides(skl.Skill)
    def required_equipment(cls) -> Mapping[str,
    equipment_pb2.ResourceSelector]:
      # create a camera equipment slot for the skill
      return {
          camera_slot: cameras.make_camera_resource_selector()
      }
    ```
  - Create and use a camera in the skill:
    ```
    def execute(
        self, request: skl.ExecuteRequest, context: skl.ExecuteContext
    ) -> ...:
    ...

    # access the camera equipment slot added in `required_equipment`
    camera = cameras.Camera.create(context, 'camera_slot')

    # get the camera's intrinsic matrix (for a particular sensor) as a numpy
    # array (or use `camera.sensor_by_name('sensor_name')` to resolve by name)
    sensor_id = camera.sensor_ids[0]
    intrinsic_matrix = camera.sensors[sensor_id].intrinsic_matrix

    # capture from all of the camera's currently configured sensors
    capture_result = camera.capture()
    for sensor_id, sensor_image in capture_result.sensor_images_by_id.items():
      # access each sensor's image buffer using sensor_image.array, e.g.:
      array = sensor_image.array  # type: np.ndarray
      logging.info(
          "Sensor %d (%s)", sensor_id, sensor_image.sensor_name
      )
      pixel_type = None
      if array.dtype.metadata is not None:
        pixel_type = array.dtype.metadata.get(
            image_utils.Metadata.Keys.PIXEL_TYPE
        )
      logging.info("Pixel type: %s", pixel_type)
      logging.info("Image size and shape: %s, %s", array.size, array.shape)
      logging.info("Image min and max: %s, %s", array.min(), array.max())
      logging.info("Intrinsic matrix: %s", sensor_image.intrinsic_matrix)
    ```
    ...
  """

  _client: camera_client.CameraClient
  _world_client: Optional[object_world_client.ObjectWorldClient]
  _resource_handle: Optional[resource_handle_pb2.ResourceHandle]
  _world_object: Optional[object_world_resources.WorldObject]
  _display_name: str
  _factory_sensor_info_by_id: dict[int, data_classes.SensorInformation]
  _sensor_name_by_id: dict[int, str]
  _sensor_ids_by_name: dict[str, list[int]]

  config: data_classes.CameraConfig
  # Deprecated: prefer `camera.sensors[sensor_id].factory_info` (or
  # `camera.sensor_by_name(name).factory_info`).
  factory_sensor_info: Mapping[str, data_classes.SensorInformation]

  @classmethod
  def create(
      cls,
      context: skill_interface.ExecuteContext,
      slot: str,
  ) -> Camera:
    """Creates a Camera object from the skill's execution context.

    Args:
      context: The skill's current skill_interface.ExecuteContext.
      slot: The camera slot created in skill's required_equipment
        implementation.

    Returns:
      A connected Camera object with sensor information cached.
    """
    resource_handle = context.resource_handles[slot]
    world_client = context.object_world
    # TODO(timflichy): pass localgrpc.local_channel_credentials() rather than
    # use insecure channel?
    return cls.create_from_resource_handle(
        resource_handle=resource_handle,
        world_client=world_client,
    )

  @classmethod
  def create_from_resolved_dependency(
      cls,
      dep: resolved_dependency_pb2.ResolvedDependency,
      world_client: Optional[object_world_client.ObjectWorldClient] = None,
  ) -> Camera:
    """Creates a Camera object from a ResolvedDependency.

    Args:
      dep: The resolved dependency for the camera.
      world_client: Optional. The current world client, for camera pose
        information.

    Returns:
      A connected Camera object with sensor information cached. If no world
      client is available, an identity pose will be used for
      world_t_camera and all the world update methods will be a no-op.

    Raises:
      ValueError: If the camera object name is not set in `dep`.
    """
    if not dep.HasField("object") or not dep.object.name:
      raise ValueError("Camera object.name must be set in dep.")

    with asset_utils.connect(
        dep,
        _camera_config_service_interface_uri(),
        grpc_options=[("grpc.max_receive_message_length", -1)],
    ) as config_channel:
      config_stub = camera_config_service_pb2_grpc.CameraConfigServiceStub(
          config_channel
      )
      camera_config = _get_camera_config(config_stub)

    client = camera_client.CameraClient.create_from_resolved_dependency(
        dep, camera_config.identifier
    )
    return cls(
        client=client,
        camera_config=camera_config,
        asset_instance=dep,
        world_client=world_client,
    )

  @classmethod
  def create_from_resource_handle(
      cls,
      resource_handle: resource_handle_pb2.ResourceHandle,
      world_client: Optional[object_world_client.ObjectWorldClient] = None,
      channel: Optional[grpc.Channel] = None,
      channel_creds: Optional[grpc.ChannelCredentials] = None,
  ) -> Camera:
    """Creates a Camera object from the given resource handle.

    Args:
      resource_handle: The resource handle with which to connect to the camera.
      world_client: Optional. The current world client, for camera pose
        information.
      channel: Optional. The gRPC channel to the camera service.
      channel_creds: Optional. The gRPC channel credentials to use for the
        connection.

    Returns:
      A connected Camera object with sensor information cached. If no object or
      world information is available, an identity pose will be used for
      world_t_camera and all the world update methods will be a no-op.

    Raises:
      RuntimeError: The camera's config could not be parsed from the
        resource handle.
    """
    camera_config = _camera_utils.unpack_camera_config(resource_handle)
    owned_channel: grpc.Channel | None = None
    if channel is None:
      owned_channel = _camera_utils.initialize_camera_grpc_channel(
          resource_handle,
          channel_creds,
      )
      channel = owned_channel
    try:
      grpc_info = resource_handle.connection_info.grpc
      connection_params = connection.ConnectionParams(
          grpc_info.address, grpc_info.server_instance, grpc_info.header
      )
      client = camera_client.CameraClient(
          channel, connection_params, camera_config.identifier
      )
      return cls(
          client=client,
          camera_config=camera_config,
          asset_instance=resource_handle,
          world_client=world_client,
      )
    except BaseException:
      if owned_channel is not None:
        owned_channel.close()
      raise

  def __init__(
      self,
      client: camera_client.CameraClient,
      camera_config: camera_config_pb2.CameraConfig,
      asset_instance: Union[
          resolved_dependency_pb2.ResolvedDependency,
          resource_handle_pb2.ResourceHandle,
      ],
      world_client: Optional[object_world_client.ObjectWorldClient] = None,
  ):
    """Creates a Camera object from the given camera client, config and world.

    Args:
      client: The CameraClient to communicate with the camera service.
      camera_config: The CameraConfig proto.
      asset_instance: The ResolvedDependency or ResourceHandle for the camera.
      world_client: Optional. The current world client, for camera pose
        information.

    Raises:
      TypeError: If `asset_instance` is neither a `ResolvedDependency` nor a
        `ResourceHandle`.
      ValueError: If the camera display name is not set in `asset_instance`.
    """
    self._client = client
    self._world_client = world_client
    if isinstance(asset_instance, resource_handle_pb2.ResourceHandle):
      if not asset_instance.name:
        raise ValueError("Camera name must be set in asset_instance.")
      self._resource_handle = asset_instance
      self._display_name = asset_instance.name
      world_target = asset_instance
    elif isinstance(asset_instance, resolved_dependency_pb2.ResolvedDependency):
      if (
          not asset_instance.HasField("object")
          or not asset_instance.object.name
      ):
        raise ValueError("Camera object.name must be set in asset_instance.")
      self._resource_handle = None
      self._display_name = asset_instance.object.name
      world_target = self._display_name
    else:
      raise TypeError(
          "asset_instance must be a ResolvedDependency or ResourceHandle."
      )

    self._world_object = (
        self._world_client.get_object(world_target)
        if self._world_client is not None
        else None
    )
    self._factory_sensor_info_by_id = {}
    self._sensor_name_by_id = {}
    self._sensor_ids_by_name = {}

    self.config = data_classes.CameraConfig(camera_config)
    self.factory_sensor_info = {}

    # attempt to describe cameras to get factory configurations
    try:
      describe_camera_proto = self._client.describe_camera()
      sorted_sensors = sorted(describe_camera_proto.sensors, key=lambda s: s.id)
      self._factory_sensor_info_by_id = {
          sensor_proto.id: data_classes.SensorInformation(sensor_proto)
          for sensor_proto in sorted_sensors
      }
      for info in self._factory_sensor_info_by_id.values():
        self._sensor_name_by_id[info.sensor_id] = info.display_name
        self._sensor_ids_by_name.setdefault(info.display_name, []).append(
            info.sensor_id
        )
        self.factory_sensor_info[info.display_name] = info
    except grpc.RpcError as e:
      logging.warning("Could not load factory configuration: %s", e)

  @property
  def identifier(self) -> Optional[str]:
    """Camera identifier."""
    return self.config.identifier

  @property
  def display_name(self) -> str:
    """Camera display name."""
    return self._display_name

  @property
  def resource_handle(self) -> resource_handle_pb2.ResourceHandle:
    """Camera resource handle.

    Raises:
      ValueError: If the camera was not created from a resource handle.
    """
    if self._resource_handle is None:
      raise ValueError("Camera was not created from a resource handle.")
    return self._resource_handle

  @property
  def sensors(self) -> Mapping[int, Sensor]:
    """Mapping of canonical sensor IDs to Sensor views, sorted by ID.

    Includes all sensors known from `DescribeCamera` and
    `self.config.sensor_configs`, so configured sensors remain accessible by ID
    even when `DescribeCamera` fails during initialization.
    """

    all_ids = sorted(
        self._factory_sensor_info_by_id.keys()
        | self.config.sensor_configs.keys()
    )
    return {
        sensor_id: Sensor(
            id=sensor_id,
            factory_info=self._factory_sensor_info_by_id.get(sensor_id),
            config=self.config.sensor_configs.get(sensor_id),
        )
        for sensor_id in all_ids
    }

  @property
  def sensor_names(self) -> list[str]:
    """List of sensor names."""
    return list(self.factory_sensor_info.keys())

  @property
  def sensor_ids(self) -> list[int]:
    """List of canonical sensor IDs, sorted ascending.

    Matches `self.sensors.keys()` and therefore includes sensors present only in
    `self.config.sensor_configs` (for example, when `DescribeCamera` failed or
    omitted a configured sensor). Configured-only IDs may be absent from
    `sensor_id_to_name` and `factory_sensor_info`.
    """
    return list(self.sensors.keys())

  @property
  def sensor_id_to_name(self) -> Mapping[int, str]:
    """Mapping of sensor ids to sensor names."""
    return self._sensor_name_by_id

  def _find_sensor_by_name(self, sensor_name: str) -> Sensor | None:
    """Returns the unique Sensor matching `sensor_name`, or None if missing."""
    matching_ids = self._sensor_ids_by_name.get(sensor_name, ())
    if not matching_ids:
      return None
    if len(matching_ids) > 1:
      raise ValueError(
          f"Ambiguous sensor name {sensor_name!r}; matches sensor IDs"
          f" {matching_ids}."
      )
    return self.sensors[matching_ids[0]]

  def sensor_by_name(self, sensor_name: str) -> Sensor:
    """Looks up a sensor by its factory display name.

    Args:
      sensor_name: The desired sensor's factory display name.

    Returns:
      The matching `Sensor` view.

    Raises:
      ValueError: If factory sensor info is unavailable, `sensor_name` is
        unknown, or multiple sensors share `sensor_name`.
    """
    if not self._factory_sensor_info_by_id:
      raise ValueError(
          "No factory sensor info found, cannot find sensor id for"
          f" {sensor_name!r}"
      )
    sensor = self._find_sensor_by_name(sensor_name)
    if sensor is None:
      raise ValueError(f"Invalid sensor name: {sensor_name!r}")
    return sensor

  @property
  def sensor_dimensions(self) -> Mapping[str, tuple[int, int]]:
    """Mapping of sensor name to the sensor's intrinsic dimensions (width, height).

    Deprecated:
      Prefer `camera.sensors[sensor_id].dimensions` (or
      `camera.sensor_by_name(name).dimensions`).
    """
    return {
        sensor_name: sensor_info.dimensions
        for sensor_name, sensor_info in self.factory_sensor_info.items()
    }

  def sensor_info(
      self, sensor_name: str
  ) -> Optional[data_classes.SensorInformation]:
    """Get factory sensor information by name.

    Deprecated:
      Prefer `camera.sensors[sensor_id].factory_info` (or
      `camera.sensor_by_name(name).factory_info`).

    Args:
      sensor_name: The desired sensor name.

    Returns:
      The sensor's factory information or None if it could not be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.factory_info if sensor is not None else None

  def sensor_config(
      self, sensor_name: str
  ) -> Optional[data_classes.SensorConfig]:
    """Get sensor configuration by name.

    Deprecated:
      Prefer `camera.sensors[sensor_id].config` (or
      `camera.sensor_by_name(name).config`).

    Args:
      sensor_name: The desired sensor name.

    Returns:
      The sensor's configuration or None if it could not be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.config if sensor is not None else None

  def camera_params(
      self, sensor_name: str
  ) -> Optional[data_classes.CameraParams]:
    """Get the camera params of a specific sensor, falling back to factory settings if missing.

    Deprecated:
      Prefer `camera.sensors[sensor_id].camera_params` (or
      `camera.sensor_by_name(name).camera_params`).

    Args:
      sensor_name: The desired sensor name.

    Returns:
      The sensor's CameraParams or None if it could not be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.camera_params if sensor is not None else None

  def intrinsic_matrix(self, sensor_name: str) -> Optional[np.ndarray]:
    """Get the intrinsic matrix of a specific sensor (for multi-sensor cameras), falling back to factory settings if the intrinsic params are missing from the sensor config.

    Deprecated:
      Prefer `camera.sensors[sensor_id].intrinsic_matrix` (or
      `camera.sensor_by_name(name).intrinsic_matrix`).

    Args:
      sensor_name: The desired sensor name.

    Returns:
      The sensor's intrinsic matrix or None if it could not be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.intrinsic_matrix if sensor is not None else None

  def distortion_params(self, sensor_name: str) -> Optional[np.ndarray]:
    """Get the distortion params of a specific sensor (for multi-sensor cameras), falling back to factory settings if distortion params are missing from the sensor config.

    Deprecated:
      Prefer `camera.sensors[sensor_id].distortion_params` (or
      `camera.sensor_by_name(name).distortion_params`).

    Args:
      sensor_name: The desired sensor name.

    Returns:
      The distortion params (k1, k2, p1, p2, [k3, [k4, k5, k6, [s1, s2, s3, s4,
        [tx, ty]]]]) or None if it couldn't be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.distortion_params if sensor is not None else None

  @property
  def world_object(self) -> Optional[object_world_resources.WorldObject]:
    """Camera world object."""
    return self._world_object

  def get_world_t_camera(self) -> pose3.Pose3 | None:
    """Queries the camera's current pose in the world frame.

    Issues an RPC to `ObjectWorldClient` when attached to a world.

    Returns:
      The `world_t_camera` pose, or None if no world client or world object is
      associated with this camera.

    Raises:
      grpc.RpcError: A gRPC error occurred while querying the world.
    """
    if self._world_client is None or self._world_object is None:
      return None
    return self._world_client.get_transform(
        node_a=self._world_client.root,
        node_b=self._world_object,
    )

  def get_world_t_sensor(self, sensor_id: int) -> pose3.Pose3 | None:
    """Queries a sensor's current pose in the world frame.

    Issues an RPC to `ObjectWorldClient` when attached to a world and the sensor
    has a known `camera_t_sensor` transform.

    Args:
      sensor_id: Canonical sensor identifier.

    Returns:
      The `world_t_sensor` pose, or None if `sensor_id` is unknown, has no
      `camera_t_sensor`, or no world client or world object is associated with
      this camera.

    Raises:
      grpc.RpcError: A gRPC error occurred while querying the world.
    """
    sensor = self.sensors.get(sensor_id)
    if sensor is None or sensor.camera_t_sensor is None:
      return None
    world_t_camera = self.get_world_t_camera()
    if world_t_camera is None:
      return None
    return world_t_camera.multiply(sensor.camera_t_sensor)

  @property
  def world_t_camera(self) -> pose3.Pose3:
    """Camera world pose.

    Deprecated:
      Prefer `get_world_t_camera()`, which makes the world-service RPC explicit
      and returns None instead of an identity pose when detached from a world.
    """
    pose = self.get_world_t_camera()
    if pose is None:
      logging.warning(
          "World client or world object is None, returning identity pose."
      )
      return pose3.Pose3()
    return pose

  def camera_t_sensor(self, sensor_name: str) -> Optional[pose3.Pose3]:
    """Get the sensor camera_t_sensor pose, falling back to factory settings if pose is missing from the sensor config.

    Deprecated:
      Prefer `camera.sensors[sensor_id].camera_t_sensor` (or
      `camera.sensor_by_name(name).camera_t_sensor`).

    Args:
      sensor_name: The desired sensor's name.

    Returns:
      The pose3.Pose3 of the sensor relative to the pose of the camera itself or
        None if it couldn't be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    sensor = self._find_sensor_by_name(sensor_name)
    return sensor.camera_t_sensor if sensor is not None else None

  def world_t_sensor(self, sensor_name: str) -> Optional[pose3.Pose3]:
    """Get the sensor world_t_sensor pose, falling back to factory settings for camera_t_sensor if pose is missing from the sensor config.

    Deprecated:
      Prefer `camera.get_world_t_sensor(sensor_id)` (or
      `camera.get_world_t_camera()` composed with `sensor.camera_t_sensor`).

    Args:
      sensor_name: The desired sensor's name.

    Returns:
      The pose3.Pose3 of the sensor relative to the pose of the world or None if
        it couldn't be found.

    Raises:
      ValueError: Multiple sensors share `sensor_name`.
    """
    camera_t_sensor = self.camera_t_sensor(sensor_name)
    if camera_t_sensor is None:
      return None
    return self.world_t_camera.multiply(camera_t_sensor)

  def update_world_t_camera(self, world_t_camera: pose3.Pose3) -> None:
    """Update camera world pose relative to world root.

    Args:
      world_t_camera: The new world_t_camera pose.
    """
    if self._world_client is None or self._world_object is None:
      return
    self._world_client.update_transform(
        node_a=self._world_client.root,
        node_b=self._world_object,
        a_t_b=world_t_camera,
        node_to_update=self._world_object,
    )

  def update_camera_t_other(
      self,
      other: object_world_resources.TransformNode,
      camera_t_other: pose3.Pose3,
  ) -> None:
    """Update camera world pose relative to another object.

    Args:
      other: The other object.
      camera_t_other: The relative transform.
    """
    if self._world_client is None or self._world_object is None:
      return
    self._world_client.update_transform(
        node_a=self._world_object,
        node_b=other,
        a_t_b=camera_t_other,
        node_to_update=self._world_object,
    )

  def update_other_t_camera(
      self,
      other: object_world_resources.TransformNode,
      other_t_camera: pose3.Pose3,
  ) -> None:
    """Update camera world pose relative to another object.

    Args:
      other: The other object.
      other_t_camera: The relative transform.
    """
    if self._world_client is None or self._world_object is None:
      return
    self._world_client.update_transform(
        node_a=other,
        node_b=self._world_object,
        a_t_b=other_t_camera,
        node_to_update=self._world_object,
    )

  def _capture(
      self,
      camera_config: data_classes.CameraConfig | None = None,
      timeout: datetime.timedelta | None = None,
      deadline: datetime.datetime | None = None,
      sensor_ids: Sequence[int] | None = None,
      skip_undistortion: bool = False,
      data_logger_context: context_pb2.Context | None = None,
  ) -> data_classes.CaptureResult:
    """Capture from the camera and return a CaptureResult."""
    deadline = deadline or (
        datetime.datetime.now() + timeout if timeout is not None else None
    )
    camera_config_proto = (
        camera_config.proto if camera_config is not None else None
    )
    capture_result_proto = self._client.capture(
        camera_config=camera_config_proto,
        timeout=timeout,
        deadline=deadline,
        sensor_ids=sensor_ids,
        skip_undistortion=skip_undistortion,
        data_logger_context=data_logger_context,
    )
    return data_classes.CaptureResult(
        capture_result_proto, self._sensor_name_by_id, self.world_t_camera
    )

  def _validate_camera_config(
      self,
      camera_config: Optional[data_classes.CameraConfig],
  ) -> data_classes.CameraConfig:
    """Returns `camera_config` (or `self.config`) after validating its identifier."""
    if camera_config is None:
      return self.config
    if camera_config.proto.identifier != self.config.proto.identifier:
      raise ValueError(
          "The identifier in camera_config does not match the identifier"
          " this camera was instantiated with."
      )
    return camera_config

  def _resolve_sensor_ids(
      self,
      sensor_names: list[str] | None,
      sensor_ids: Sequence[int] | None = None,
  ) -> list[int] | None:
    """Resolves requested sensor names or passes through explicit sensor IDs."""
    if sensor_names is not None and sensor_ids is not None:
      raise ValueError("Cannot specify both `sensor_names` and `sensor_ids`.")
    if sensor_ids is not None:
      return list(sensor_ids)
    if not sensor_names:
      return None
    return [self.sensor_by_name(name).id for name in sensor_names]

  def capture(
      self,
      camera_config: data_classes.CameraConfig | None = None,
      sensor_names: list[str] | None = None,
      timeout: datetime.timedelta | None = None,
      skip_undistortion: bool = False,
      *,
      sensor_ids: Sequence[int] | None = None,
      data_logger_context: context_pb2.Context | None = None,
  ) -> data_classes.CaptureResult:
    """Capture from the camera and return a CaptureResult.

    Args:
      camera_config: Optional. The camera config to use. If not specified, the
        config that was used to instantiate this class will be used. This can be
        the camera config which was retrieved from the skill context or the
        resource handle.
      sensor_names: Deprecated; prefer `sensor_ids`. An optional list of sensor
        names that will be transmitted in the response, if data was collected
        for them. This acts as a mask to limit the number of transmitted
        `SensorImage`s. If it is None or empty, all `SensorImage`s will be
        transferred. Mutually exclusive with `sensor_ids`.
      timeout: An optional timeout which is used for retrieving sensor images
        from the underlying driver implementation. If this timeout is
        implemented by the underlying camera driver, it will not spend more than
        the specified time when waiting for new sensor images, after which it
        will throw a deadline exceeded error. The timeout should be greater than
        the combined exposure and processing time. Processing times can be
        roughly estimated as a value between 10 - 50 ms. The timeout just serves
        as an upper limit to prevent blocking calls within the camera driver. In
        case of intermittent network errors users can try to increase the
        timeout. The default timeout (if None) of 500 ms works well in common
        setups.
      skip_undistortion: Whether to skip undistortion.
      sensor_ids: Optional sequence of canonical sensor IDs to transmit,
        mutually exclusive with `sensor_names`. Passed directly to the camera
        service without consulting `factory_sensor_info`. If None or empty, all
        `SensorImage`s will be transferred. Returned images are always keyed by
        canonical ID in `CaptureResult.sensor_images_by_id` (and fall back to
        `str(sensor_id)` in `CaptureResult.sensor_images` if no display name is
        cached). Duplicate display names collide (last-write-wins by sorted ID)
        in `CaptureResult.sensor_images`, so callers with duplicate display
        names should read `sensor_images_by_id`.
      data_logger_context: Optional data logger context (for example,
        `context.logging_context.data_logger_context` in a skill). Any non-None
        value—including an empty `Context()`, which
        `context.logging_context.data_logger_context` may hold when unset or in
        tests—sets `CaptureRequest.context` and triggers server-side image
        logging; only pass it when logging is enabled.

    Returns:
      A CaptureResult which contains the selected sensor images.

    Raises:
      ValueError: The matching sensors could not be found or were ambiguous,
        both `sensor_names` and `sensor_ids` were provided, or the capture
        result could not be parsed.
      ValueError: The identifier in camera_config does not match the identifier
        this camera was instantiated with.
      grpc.RpcError: A gRPC error occurred.
    """
    camera_config = self._validate_camera_config(camera_config)
    resolved_sensor_ids = self._resolve_sensor_ids(sensor_names, sensor_ids)
    try:
      return self._capture(
          camera_config=camera_config,
          timeout=timeout,
          sensor_ids=resolved_sensor_ids,
          skip_undistortion=skip_undistortion,
          data_logger_context=data_logger_context,
      )
    except grpc.RpcError as e:
      logging.warning("Could not capture from camera.")
      raise e

  def start_capture_stream(
      self,
      camera_config: data_classes.CameraConfig | None = None,
      sensor_names: list[str] | None = None,
      timeout: datetime.timedelta = (
          camera_client.DEFAULT_CAPTURE_STREAM_HANDSHAKE_TIMEOUT
      ),
      *,
      sensor_ids: Sequence[int] | None = None,
  ) -> str:
    """Starts a streaming capture.

    The captures (`intrinsic_proto.perception.v1.CaptureResult` messages) are
    streamed on the pubsub topic returned by this function. The stream continues
    until stop_capture_stream() is called.

    Args:
      camera_config: Optional. The camera config to use. If not specified, the
        config that was used to instantiate this class will be used. This can be
        the camera config which was retrieved from the skill context or the
        resource handle.
      sensor_names: Deprecated; prefer `sensor_ids`. Optional list of sensor
        names to include in the CaptureStream() request. If None or empty, all
        sensors will be used. Mutually exclusive with `sensor_ids`.
      timeout: Optional. Maximum duration to wait for the initial
        CaptureStream() response containing the topic name (does not limit the
        lifetime of the stream). Defaults to 5 seconds.
      sensor_ids: Optional. Sequence of canonical sensor IDs to include in the
        CaptureStream() request, mutually exclusive with `sensor_names`. Passed
        directly to the camera service without consulting `factory_sensor_info`.
        If None or empty, all sensors will be used.

    Returns:
      The pubsub topic name of the capture stream.

    Raises:
      ValueError: The identifier in camera_config does not match the identifier
        this camera was instantiated with, a requested sensor name is invalid,
        ambiguous, or factory sensor info is unavailable, both `sensor_names`
        and `sensor_ids` were provided, timeout is not positive, or the stream
        terminates without returning a response.
      RuntimeError: A capture stream is already active on this camera.
      TimeoutError: The initial stream response was not received within timeout.
      grpc.RpcError: A gRPC error occurred while starting the stream.
    """
    camera_config = self._validate_camera_config(camera_config)
    resolved_sensor_ids = self._resolve_sensor_ids(sensor_names, sensor_ids)
    return self._client.start_capture_stream(
        camera_config=camera_config.proto,
        sensor_ids=resolved_sensor_ids,
        timeout=timeout,
    ).topic_name

  def stop_capture_stream(self) -> None:
    """Stops the streaming capture."""
    self._client.stop_capture_stream()

  def read_camera_setting_properties(
      self,
      name: str,
  ) -> Union[
      settings_pb2.FloatSettingProperties,
      settings_pb2.IntegerSettingProperties,
      settings_pb2.EnumSettingProperties,
  ]:
    """Read the properties of a camera setting by name.

    These settings vary for different types of cameras, but generally conform to
    the GenICam Standard Features Naming
    Convention (SFNC):
    https://www.emva.org/wp-content/uploads/GenICam_SFNC_v2_7.pdf.

    Args:
      name: The setting name.

    Returns:
      The setting properties, which can be used to validate that a particular
        setting is supported.

    Raises:
      ValueError: Setting properties type could not be parsed.
      grpc.RpcError: A gRPC error occurred.
    """
    try:
      camera_setting_properties_proto = (
          self._client.read_camera_setting_properties(name=name)
      )

      setting_properties = camera_setting_properties_proto.WhichOneof(
          "setting_properties"
      )
      if setting_properties == "float_properties":
        return camera_setting_properties_proto.float_properties
      elif setting_properties == "integer_properties":
        return camera_setting_properties_proto.integer_properties
      elif setting_properties == "enum_properties":
        return camera_setting_properties_proto.enum_properties
      else:
        raise ValueError(
            f"Could not parse setting_properties: {setting_properties}."
        )
    except grpc.RpcError as e:
      logging.warning("Could not read camera setting properties.")
      raise e

  def read_camera_setting(
      self,
      name: str,
  ) -> Union[int, float, bool, str]:
    """Read a camera setting by name.

    These settings vary for different types of cameras, but generally conform to
    the GenICam Standard Features Naming
    Convention (SFNC):
    https://www.emva.org/wp-content/uploads/GenICam_SFNC_v2_7.pdf.

    Args:
      name: The setting name.

    Returns:
      The current camera setting.

    Raises:
      ValueError: Setting type could not be parsed.
      grpc.RpcError: A gRPC error occurred.
    """
    try:
      camera_setting_proto = self._client.read_camera_setting(name=name)

      value = camera_setting_proto.WhichOneof("value")
      if value == "integer_value":
        return camera_setting_proto.integer_value
      elif value == "float_value":
        return camera_setting_proto.float_value
      elif value == "bool_value":
        return camera_setting_proto.bool_value
      elif value == "string_value":
        return camera_setting_proto.string_value
      elif value == "enumeration_value":
        return camera_setting_proto.enumeration_value
      elif value == "command_value":
        return "command"
      else:
        raise ValueError(f"Could not parse value: {value}.")
    except grpc.RpcError as e:
      logging.warning("Could not read camera setting.")
      raise e

  def update_camera_setting(
      self,
      name: str,
      value: Union[int, float, bool, str],
  ) -> None:
    """Update a camera setting.

    These settings vary for different types of cameras, but generally conform to
    the GenICam Standard Features Naming
    Convention (SFNC):
    https://www.emva.org/wp-content/uploads/GenICam_SFNC_v2_7.pdf.

    Args:
      name: The setting name.
      value: The desired setting value.

    Raises:
      ValueError: Setting type could not be parsed or value doesn't match type.
      grpc.RpcError: A gRPC error occurred.
    """
    try:
      # Cannot get sufficient type information from just
      # `Union[int, float, bool, str]`, so read the setting first and then
      # update its value.
      setting = self._client.read_camera_setting(name=name)
      value_type = setting.WhichOneof("value")
      if value_type == "integer_value":
        if not isinstance(value, int):
          raise ValueError(f"Expected int value for {name} but got '{value}'")
        setting.integer_value = value
      elif value_type == "float_value":
        # allow int values to be casted to float, but not vice versa
        if isinstance(value, int):
          value = float(value)
        if not isinstance(value, float):
          raise ValueError(f"Expected float value for {name} but got '{value}'")
        setting.float_value = value
      elif value_type == "bool_value":
        if not isinstance(value, bool):
          raise ValueError(f"Expected bool value for {name} but got '{value}'")
        setting.bool_value = value
      elif value_type == "string_value":
        if not isinstance(value, str):
          raise ValueError(
              f"Expected string value for {name} but got '{value}'"
          )
        setting.string_value = value
      elif value_type == "enumeration_value":
        if not isinstance(value, str):
          raise ValueError(
              f"Expected enumeration value string for {name} but got '{value}'"
          )
        setting.enumeration_value = value
      elif value_type == "command_value":
        # no need to check value contents
        setting.command_value.CopyFrom(empty_pb2.Empty())
      else:
        raise ValueError(f"Could not parse value: {value_type}.")

      self._client.update_camera_setting(setting=setting)
    except grpc.RpcError as e:
      logging.warning("Could not update camera setting.")
      raise e
