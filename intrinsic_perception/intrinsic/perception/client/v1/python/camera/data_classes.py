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

"""Common camera data classes."""

from __future__ import annotations

from collections.abc import Mapping
from collections.abc import Sequence
import datetime
import mmap
import pickle
from typing import Optional

import numpy as np

from intrinsic.math.python import pose3
from intrinsic.math.python import proto_conversion as math_proto_conversion
from intrinsic.perception.client.v1.python import _kvstore_utils
from intrinsic.perception.client.v1.python import image_utils
from intrinsic.perception.client.v1.python.camera import _camera_utils
from intrinsic.perception.proto.v1 import camera_config_pb2
from intrinsic.perception.proto.v1 import camera_params_pb2
from intrinsic.perception.proto.v1 import camera_service_pb2
from intrinsic.perception.proto.v1 import capture_result_pb2
from intrinsic.perception.proto.v1 import sensor_config_pb2
from intrinsic.perception.proto.v1 import sensor_image_pb2


class CameraParams:
  """Convenience wrapper for CameraParams."""

  _proto: camera_params_pb2.CameraParams

  def __init__(self, camera_params: camera_params_pb2.CameraParams):
    if camera_params is None:
      raise ValueError("CameraParams cannot be None.")

    self._proto = camera_params

  @property
  def proto(self) -> camera_params_pb2.CameraParams:
    """Returns the camera params proto."""
    return self._proto

  @property
  def dimensions(self) -> tuple[int, int]:
    """Camera intrinsic dimensions (width, height)."""
    ip = self._proto.intrinsic_params
    return _camera_utils.extract_intrinsic_dimensions(ip)

  @property
  def intrinsic_matrix(self) -> np.ndarray:
    """Camera intrinsic matrix."""
    ip = self._proto.intrinsic_params
    return _camera_utils.extract_intrinsic_matrix(ip)

  @property
  def distortion_params(self) -> Optional[np.ndarray]:
    """Camera distortion params; (k1, k2, p1, p2, [k3, [k4, k5, k6, [s1, s2, s3, s4, [tx, ty]]]]) or None."""
    if not self._proto.HasField("distortion_params"):
      return None
    return _camera_utils.extract_distortion_params(
        self._proto.distortion_params
    )


class SensorInformation:
  """Convenience wrapper for SensorInformation."""

  _proto: camera_service_pb2.SensorInformation

  def __init__(self, sensor_information: camera_service_pb2.SensorInformation):
    if sensor_information is None:
      raise ValueError("Sensor information cannot be None.")

    self._proto = sensor_information

  @property
  def proto(self) -> camera_service_pb2.SensorInformation:
    """Returns the sensor information proto."""
    return self._proto

  @property
  def sensor_id(self) -> int:
    """Sensor id."""
    return self._proto.id

  @property
  def display_name(self) -> str:
    """Sensor name."""
    return self._proto.display_name

  @property
  def factory_camera_params(self) -> Optional[CameraParams]:
    """Sensor factory camera params."""
    if not self._proto.HasField("factory_camera_params"):
      return None
    return CameraParams(self._proto.factory_camera_params)

  @property
  def factory_intrinsic_matrix(self) -> Optional[np.ndarray]:
    """Sensor factory intrinsic matrix."""
    if self.factory_camera_params is None:
      return None
    return self.factory_camera_params.intrinsic_matrix

  @property
  def factory_distortion_params(self) -> Optional[np.ndarray]:
    """Sensor factory distortion params; (k1, k2, p1, p2, [k3, [k4, k5, k6, [s1, s2, s3, s4, [tx, ty]]]]) or None."""
    if self.factory_camera_params is None:
      return None
    return self.factory_camera_params.distortion_params

  @property
  def camera_t_sensor(self) -> Optional[pose3.Pose3]:
    """Camera to sensor pose."""
    if not self._proto.HasField("camera_t_sensor"):
      return None
    return math_proto_conversion.pose_from_proto(self._proto.camera_t_sensor)

  @property
  def dimensions(self) -> tuple[int, int]:
    """Sensor dimensions (width, height)."""
    dimensions = self._proto.dimensions
    return _camera_utils.extract_dimensions(dimensions)


class SensorConfig:
  """Convenience wrapper for SensorConfig."""

  _proto: sensor_config_pb2.SensorConfig

  def __init__(self, sensor_config: sensor_config_pb2.SensorConfig):
    if sensor_config is None:
      raise ValueError("Sensor config cannot be None.")

    self._proto = sensor_config

  @property
  def proto(self) -> sensor_config_pb2.SensorConfig:
    """Returns the sensor config proto."""
    return self._proto

  @property
  def sensor_id(self) -> int:
    """Sensor id."""
    return self._proto.id

  @property
  def camera_t_sensor(self) -> Optional[pose3.Pose3]:
    """Camera to sensor pose."""
    if not self._proto.HasField("camera_t_sensor"):
      return None
    return math_proto_conversion.pose_from_proto(self._proto.camera_t_sensor)

  @property
  def camera_params(self) -> Optional[CameraParams]:
    """Sensor camera params."""
    if not self._proto.HasField("camera_params"):
      return None
    return CameraParams(self._proto.camera_params)

  @property
  def dimensions(self) -> Optional[tuple[int, int]]:
    """Sensor intrinsic dimensions (width, height)."""
    camera_params = self.camera_params
    if camera_params is None:
      return None
    return camera_params.dimensions

  @property
  def intrinsic_matrix(self) -> Optional[np.ndarray]:
    """Sensor intrinsic matrix."""
    camera_params = self.camera_params
    if camera_params is None:
      return None
    return camera_params.intrinsic_matrix

  @property
  def distortion_params(self) -> Optional[np.ndarray]:
    """Sensor distortion params; (k1, k2, p1, p2, [k3, [k4, k5, k6, [s1, s2, s3, s4, [tx, ty]]]]) or None."""
    camera_params = self.camera_params
    if camera_params is None:
      return None
    return camera_params.distortion_params


class CameraConfig:
  """Convenience wrapper for CameraConfig."""

  _proto: camera_config_pb2.CameraConfig

  sensor_configs: Mapping[int, SensorConfig]

  def __init__(self, camera_config: camera_config_pb2.CameraConfig):
    if camera_config is None:
      raise ValueError("Camera config cannot be None.")

    self._proto = camera_config
    self.sensor_configs = {
        sensor_config.id: SensorConfig(sensor_config)
        for sensor_config in self._proto.sensor_configs
    }

  @property
  def proto(self) -> camera_config_pb2.CameraConfig:
    """Returns the camera config proto."""
    return self._proto

  @property
  def identifier(self) -> Optional[str]:
    """Camera identifier."""
    return _camera_utils.extract_identifier(self._proto)


class SensorImage:
  """Convenience wrapper for SensorImage."""

  _proto: sensor_image_pb2.SensorImage
  _sensor_name: str
  _sensor_image_buffer: np.ndarray
  _world_t_camera: Optional[pose3.Pose3]

  config: SensorConfig

  def __init__(
      self,
      sensor_image: sensor_image_pb2.SensorImage,
      sensor_name: str,
      world_t_camera: Optional[pose3.Pose3] = None,
      *,
      resolved_bytes: Optional[_kvstore_utils.ByteBuffer] = None,
  ):
    """Creates a pure in-memory SensorImage wrapper.

    Args:
      sensor_image: The `SensorImage` protobuf message to wrap.
      sensor_name: Display name or stringified ID for this sensor.
      world_t_camera: Optional camera pose in the world frame.
      resolved_bytes: Optional pre-fetched read-only raw or encoded PEP 3118
        byte buffer (`bytes`, read-only `memoryview`, or `pubsub.RawBuffer`).
        When provided, bypasses inline `buffer.data` reads; required when
        `sensor_image.buffer.buffer_storage_location` is set.

    Raises:
      TypeError: If `resolved_bytes` is `str`, mutable, or not a read-only
        PEP 3118 buffer.
      ValueError: If `sensor_image` or `sensor_image.buffer` is missing, if
        `buffer_storage_location` is set without `resolved_bytes`, or if the
        image buffer cannot be deserialized.
    """
    if sensor_image is None:
      raise ValueError("Sensor image cannot be None.")
    if not sensor_image.HasField("buffer"):
      raise ValueError("Sensor image buffer cannot be None.")
    if (
        sensor_image.buffer.HasField("buffer_storage_location")
        and resolved_bytes is None
    ):
      raise ValueError(
          "SensorImage buffer uses external buffer_storage_location and cannot"
          " be resolved implicitly in memory; use"
          " capture_result_storage.load_capture_result or"
          " materialize_capture_result_buffers (or pass resolved_bytes)."
      )

    self._proto = sensor_image
    self._sensor_name = sensor_name
    self._world_t_camera = world_t_camera

    try:
      if not self._proto.buffer:
        raise ValueError("No image buffer provided.")

      self._sensor_image_buffer = image_utils.deserialize_image_buffer(
          self._proto.buffer,
          resolved_bytes=resolved_bytes,
      )
    except ValueError as e:
      raise ValueError("Could not deserialize sensor image buffer.") from e

    self.config = SensorConfig(self._proto.sensor_config)

  @property
  def proto(self) -> sensor_image_pb2.SensorImage:
    """Returns the sensor image proto."""
    return self._proto

  @property
  def sensor_id(self) -> int:
    """Sensor id."""
    return self.config.sensor_id

  @property
  def sensor_name(self) -> str:
    """Sensor name."""
    return self._sensor_name

  @property
  def camera_t_sensor(self) -> Optional[pose3.Pose3]:
    """Sensor pose relative to camera."""
    return self.config.camera_t_sensor

  @property
  def world_t_sensor(self) -> Optional[pose3.Pose3]:
    """Sensor world pose."""
    if self._world_t_camera is None:
      return None
    if self.camera_t_sensor is None:
      return self._world_t_camera
    return self._world_t_camera.multiply(self.camera_t_sensor)

  @property
  def camera_params(self) -> Optional[CameraParams]:
    """Sensor camera params."""
    return self.config.camera_params

  @property
  def dimensions(self) -> Optional[tuple[int, int]]:
    """Sensor intrinsic dimensions (width, height)."""
    return self.config.dimensions

  @property
  def intrinsic_matrix(self) -> Optional[np.ndarray]:
    """Sensor intrinsic matrix."""
    return self.config.intrinsic_matrix

  @property
  def distortion_params(self) -> Optional[np.ndarray]:
    """Sensor distortion params; (k1, k2, p1, p2, [k3, [k4, k5, k6, [s1, s2, s3, s4, [tx, ty]]]]) or None."""
    return self.config.distortion_params

  @property
  def capture_at(self) -> datetime.datetime:
    """Returns the capture time of the sensor image."""
    return self._proto.acquisition_time.ToDatetime()

  @property
  def array(self) -> np.ndarray:
    """Converts the sensor image to a numpy array."""
    return self._sensor_image_buffer

  @property
  def shape(self) -> tuple[int, int, int]:
    """Returns the shape of the sensor image."""
    return self._sensor_image_buffer.shape


class CaptureResult:
  """Convenience wrapper for CaptureResult."""

  _proto: capture_result_pb2.CaptureResult
  _sensor_names: Optional[Mapping[int, str]]
  _sensor_images: dict[str, SensorImage]
  _sensor_images_by_id: dict[int, SensorImage]
  _resolved_bytes_by_index: tuple[Optional[_kvstore_utils.ByteBuffer], ...]

  def __init__(
      self,
      capture_result: capture_result_pb2.CaptureResult,
      sensor_names: Optional[Mapping[int, str]] = None,
      world_t_camera: Optional[pose3.Pose3] = None,
      *,
      resolved_bytes_by_index: Optional[
          Sequence[Optional[_kvstore_utils.ByteBuffer]]
      ] = None,
  ):
    """Creates a pure in-memory CaptureResult wrapper.

    Args:
      capture_result: The `CaptureResult` protobuf message to wrap.
      sensor_names: Optional mapping from `sensor_id` to display name.
      world_t_camera: Optional camera pose in the world frame.
      resolved_bytes_by_index: Optional sequence aligned with
        `capture_result.sensor_images` providing pre-fetched read-only PEP 3118
        byte buffers (`bytes`, read-only `memoryview`, or `pubsub.RawBuffer`)
        for sensors backed by `buffer_storage_location` (use `None` for inline
        sensors). Required when any sensor uses `buffer_storage_location`.

    Raises:
      TypeError: If any non-`None` entry in `resolved_bytes_by_index` is `str`,
        mutable, or not a read-only PEP 3118 buffer.
      ValueError: If `capture_result` is `None` or has no sensor images, if
        `resolved_bytes_by_index` is not a sequence matching `sensor_images`
        length, or if any sensor image fails validation or deserialization.
    """
    if capture_result is None:
      raise ValueError("Capture result cannot be None.")
    if not capture_result.sensor_images:
      raise ValueError("Capture result does not contain any sensor images.")

    if resolved_bytes_by_index is not None:
      if not isinstance(resolved_bytes_by_index, Sequence) or isinstance(
          resolved_bytes_by_index, (bytes, bytearray, memoryview, str)
      ):
        raise ValueError(
            "resolved_bytes_by_index must be a sequence of"
            " Optional[ByteBuffer]."
        )
      resolved_tuple = tuple(resolved_bytes_by_index)
      if len(resolved_tuple) != len(capture_result.sensor_images):
        raise ValueError(
            f"resolved_bytes_by_index length ({len(resolved_tuple)}) must match"
            f" sensor_images length ({len(capture_result.sensor_images)})."
        )
    else:
      resolved_tuple = ()

    self._proto = capture_result
    self._sensor_names = sensor_names
    self._sensor_images = {}
    self._sensor_images_by_id = {}

    # Insert items ordered by sensor_id, since dictionaries preserve insertion
    # order.
    indexed_sensor_images = sorted(
        enumerate(self._proto.sensor_images),
        key=lambda item: item[1].sensor_config.id,
    )
    for orig_idx, sensor_image in indexed_sensor_images:
      sensor_id = sensor_image.sensor_config.id
      sensor_name_or_id = (
          self._sensor_names[sensor_id]
          if self._sensor_names is not None and sensor_id in self._sensor_names
          else str(sensor_id)
      )
      resolved_bytes = resolved_tuple[orig_idx] if resolved_tuple else None
      wrapped = SensorImage(
          sensor_image,
          sensor_name_or_id,
          world_t_camera,
          resolved_bytes=resolved_bytes,
      )
      self._sensor_images_by_id[sensor_id] = wrapped
      self._sensor_images[sensor_name_or_id] = wrapped
    self._resolved_bytes_by_index = tuple(
        memoryview(raw_buffer)
        if isinstance(raw_buffer, (memoryview, mmap.mmap, pickle.PickleBuffer))
        else raw_buffer
        for raw_buffer in resolved_tuple
    )

  def to_materialized_proto(
      self,
      *,
      out: Optional[capture_result_pb2.CaptureResult] = None,
  ) -> capture_result_pb2.CaptureResult:
    """Returns a `CaptureResult` proto with pre-resolved buffer bytes inlined.

    Operates purely in memory using `resolved_bytes_by_index` supplied during
    construction without performing any `KeyValueStore` I/O.

    Args:
      out: Optional destination `CaptureResult` protobuf to populate in place
        (for example, an element returned by `repeated_field.add()`), avoiding a
        second copy of large image payloads. Allocates a new message if `None`.

    Returns:
      The populated `CaptureResult` protobuf (`out` when provided).

    Raises:
      ValueError: If `out` is `self.proto`.
    """
    if out is self._proto:
      raise ValueError("out cannot be the CaptureResult's backing proto.")
    materialized = capture_result_pb2.CaptureResult() if out is None else out
    materialized.CopyFrom(self._proto)
    for orig_idx, raw_bytes in enumerate(self._resolved_bytes_by_index):
      if raw_bytes is not None and orig_idx < len(materialized.sensor_images):
        materialized.sensor_images[orig_idx].buffer.data = bytes(raw_bytes)
    return materialized

  @property
  def proto(self) -> capture_result_pb2.CaptureResult:
    """Returns the capture result proto."""
    return self._proto

  @property
  def capture_at(self) -> datetime.datetime:
    """Returns the capture time of the capture result."""
    return self._proto.capture_at.ToDatetime()

  @property
  def sensor_names(self) -> list[str]:
    """Returns the sensor names from the capture result."""
    return list(self._sensor_images.keys())

  @property
  def sensor_ids(self) -> list[int]:
    """Returns the sensor IDs from the capture result, sorted ascending."""
    return list(self._sensor_images_by_id.keys())

  @property
  def sensor_images(self) -> Mapping[str, SensorImage]:
    """Returns the sensor images from the capture result."""
    return self._sensor_images

  @property
  def sensor_images_by_id(self) -> Mapping[int, SensorImage]:
    """Returns the sensor images from the capture result keyed by sensor ID.

    Unlike `sensor_images`, where duplicate display names collide
    (last-write-wins by sorted ID), this mapping preserves all distinct sensor
    IDs.
    """
    return self._sensor_images_by_id

  @property
  def sensor_image_buffers(self) -> Mapping[str, np.ndarray]:
    """Returns the sensor images from the capture result as numpy arrays."""
    return {
        sensor_name: sensor_image.array
        for sensor_name, sensor_image in self._sensor_images.items()
    }
