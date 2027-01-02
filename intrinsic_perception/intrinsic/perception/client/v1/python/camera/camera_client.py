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

"""Base camera class wrapping gRPC connection and calls."""

from __future__ import annotations

from collections.abc import Iterator
from collections.abc import Sequence
from concurrent import futures
import dataclasses
import datetime
import sys
import threading
from typing import Optional

from absl import logging
import grpc

from intrinsic.assets import interface_utils
from intrinsic.assets.dependencies import utils as asset_utils
from intrinsic.assets.proto.v1 import resolved_dependency_pb2
from intrinsic.logging.proto import context_pb2
from intrinsic.perception.proto.v1 import camera_config_pb2
from intrinsic.perception.proto.v1 import camera_identifier_pb2
from intrinsic.perception.proto.v1 import camera_service_pb2
from intrinsic.perception.proto.v1 import camera_service_pb2_grpc
from intrinsic.perception.proto.v1 import camera_settings_pb2
from intrinsic.perception.proto.v1 import capture_result_pb2
from intrinsic.util.grpc import connection
from intrinsic.util.grpc import error_handling
from intrinsic.util.grpc import interceptor

DEFAULT_CAPTURE_STREAM_HANDSHAKE_TIMEOUT = datetime.timedelta(seconds=5)
_STREAM_STOP_JOIN_TIMEOUT_SECONDS = 1.0


@dataclasses.dataclass(frozen=True)
class _ActiveCaptureStream:
  """Holds the active gRPC streaming call and its daemon drainer thread."""

  call: grpc.Call
  thread: threading.Thread


def _run_capture_stream(
    stream: Iterator[camera_service_pb2.CaptureStreamResponse],
    first_response: futures.Future[camera_service_pb2.CaptureStreamResponse],
) -> None:
  """Resolves `first_response` from `stream` and drains keep-alive messages."""
  try:
    response = next(stream, None)
    if response is None:
      first_response.set_exception(
          ValueError("No response received from the camera.")
      )
      return
    first_response.set_result(response)
  except grpc.RpcError as e:
    first_response.set_exception(e)
    return
  finally:
    if not first_response.done():
      first_response.set_exception(
          RuntimeError("Capture stream failed unexpectedly during startup.")
      )

  try:
    for _ in stream:
      pass
  except grpc.RpcError as e:
    if not (isinstance(e, grpc.Call) and e.code() == grpc.StatusCode.CANCELLED):
      logging.warning("Capture stream RPC ended unexpectedly: %s", e)


def _camera_service_interface_uri() -> str:
  """Returns the gRPC interface URI for the CameraService."""
  return (
      f"{interface_utils.GRPC_URI_PREFIX}"
      f"{camera_service_pb2.DESCRIPTOR.services_by_name['CameraService'].full_name}"
  )


class CameraClient:
  """Base camera class wrapping gRPC connection and calls.

  Skill users should use the `Camera` class, which provides a more pythonic
  interface.
  """

  camera_identifier: camera_identifier_pb2.CameraIdentifier
  _camera_stub: camera_service_pb2_grpc.CameraServiceStub
  # Cached on the class because module globals (such as `sys`) may already be
  # cleared when `__del__` invokes `stop_capture_stream()` during late
  # interpreter shutdown. While CPython is finalizing, waking the daemon drainer
  # thread via `cancel()` can terminate it without releasing its completion
  # lock, which would deadlock an unbounded `thread.join()`.
  _is_finalizing = staticmethod(sys.is_finalizing)
  _capture_stream_lock: threading.Lock
  _capture_stream: _ActiveCaptureStream | None = None

  @classmethod
  def create_from_resolved_dependency(
      cls,
      dep: resolved_dependency_pb2.ResolvedDependency,
      camera_identifier: camera_identifier_pb2.CameraIdentifier,
  ) -> CameraClient:
    """Creates a CameraClient object from a ResolvedDependency."""
    channel = asset_utils.connect(
        dep,
        _camera_service_interface_uri(),
        grpc_options=[("grpc.max_receive_message_length", -1)],
    )
    return cls(
        camera_channel=channel,
        connection_params=None,
        camera_identifier=camera_identifier,
    )

  def __init__(
      self,
      camera_channel: grpc.Channel,
      connection_params: Optional[connection.ConnectionParams],
      camera_identifier: camera_identifier_pb2.CameraIdentifier,
  ):
    """Creates a CameraClient object."""
    self._capture_stream_lock = threading.Lock()
    self.camera_identifier = camera_identifier

    # Create stub.
    if connection_params is not None:
      camera_channel = grpc.intercept_channel(
          camera_channel,
          interceptor.HeaderAdderInterceptor(connection_params.headers),
      )
    self._camera_stub = camera_service_pb2_grpc.CameraServiceStub(
        camera_channel
    )

  def __del__(self):
    self.stop_capture_stream()

  @error_handling.retry_on_grpc_unavailable
  def describe_camera(
      self,
  ) -> camera_service_pb2.DescribeCameraResponse:
    """Enumerates connected sensors.

    Returns:
      A camera_server_pb2.DescribeCameraResponse with the camera's sensor
      information.

    Raises:
      grpc.RpcError: A gRPC error occurred.
    """
    request = camera_service_pb2.DescribeCameraRequest(
        camera_identifier=self.camera_identifier
    )
    response = self._camera_stub.DescribeCamera(request)
    return response

  def capture(
      self,
      camera_config: camera_config_pb2.CameraConfig | None = None,
      timeout: datetime.timedelta | None = None,
      deadline: datetime.datetime | None = None,
      sensor_ids: Sequence[int] | None = None,
      skip_undistortion: bool = False,
      *,
      data_logger_context: context_pb2.Context | None = None,
  ) -> capture_result_pb2.CaptureResult:
    """Captures image data from the requested sensors of the specified camera.

    Args:
      camera_config: Optional. The camera config to use. If not specified, a
        default camera config will be created from the camera identifier that
        was used to instantiate this camera client.
      timeout: Optional. The timeout which is used for retrieving frames from
        the underlying driver implementation. If this timeout is implemented by
        the underlying camera driver, it will not spend more than the specified
        time when waiting for new frames. The timeout should be greater than the
        combined exposure and processing time. Processing times can be roughly
        estimated as a value between 10 - 50 ms. The timeout just serves as an
        upper limit to prevent blocking calls within the camera driver. In case
        of intermittent network errors users can try to increase the timeout.
        The default timeout (if unspecified) of 500 ms works well in common
        setups.
      deadline: Optional. The deadline corresponding to the timeout. This takes
        priority over the timeout.
      sensor_ids: Optional. Request data only for the following sensor ids (i.e.
        transmit mask). Empty returns all sensor images.
      skip_undistortion: Whether to skip undistortion.
      data_logger_context: Optional data logger context (for example,
        `context.logging_context.data_logger_context` in a skill). Any non-None
        value—including an empty `Context()`, which
        `context.logging_context.data_logger_context` may hold when unset or in
        tests—sets `CaptureRequest.context` and triggers server-side image
        logging; only pass it when logging is enabled.

    Returns:
      A capture_result_pb2.CaptureResult with the requested sensor images.

    Raises:
      grpc.RpcError: A gRPC error occurred.
      ValueError: When the identifier in camera_config does not match the
        identifier this client was instantiated with.
    """
    if camera_config is None:
      camera_config = camera_config_pb2.CameraConfig(
          identifier=self.camera_identifier
      )
    elif camera_config.identifier != self.camera_identifier:
      raise ValueError(
          "The identifier in camera_config does not match the identifier this"
          " camera client was instantiated with."
      )

    deadline = deadline or (
        datetime.datetime.now() + timeout if timeout is not None else None
    )
    sensor_id_list = list(sensor_ids) if sensor_ids is not None else []
    response = self._capture(
        camera_config,
        deadline,
        sensor_id_list,
        skip_undistortion,
        data_logger_context,
    )
    return response

  @error_handling.retry_on_grpc_unavailable
  def _capture(
      self,
      camera_config: camera_config_pb2.CameraConfig,
      deadline: datetime.datetime | None,
      sensor_ids: list[int],
      skip_undistortion: bool,
      data_logger_context: context_pb2.Context | None = None,
  ) -> capture_result_pb2.CaptureResult:
    """Captures image data from the requested sensors of the specified camera."""
    timeout = None
    if deadline is not None:
      timeout = deadline - datetime.datetime.now()
      if timeout <= datetime.timedelta(seconds=0):
        raise grpc.RpcError(grpc.StatusCode.DEADLINE_EXCEEDED)
    request = camera_service_pb2.CaptureRequest(camera_config=camera_config)
    if timeout is not None:
      request.timeout.FromTimedelta(timeout)
    request.sensor_ids[:] = sensor_ids
    if data_logger_context is not None:
      request.context.CopyFrom(data_logger_context)
    if skip_undistortion:
      sensor_ids_skip_undistortion = []
      if not sensor_ids:
        describe_camera_response = self.describe_camera()
        for sensor in describe_camera_response.sensors:
          sensor_ids_skip_undistortion.append(sensor.id)
      else:
        sensor_ids_skip_undistortion = sensor_ids
      for sensor_id in sensor_ids_skip_undistortion:
        request.post_processing_by_sensor_id[sensor_id].skip_undistortion = True
    if timeout is not None:
      response, _ = self._camera_stub.Capture.with_call(
          request,
          timeout=timeout.total_seconds(),
      )
    else:
      response = self._camera_stub.Capture(request)
    return response.capture_result

  def start_capture_stream(
      self,
      camera_config: camera_config_pb2.CameraConfig,
      sensor_ids: Sequence[int] | None = None,
      timeout: datetime.timedelta = DEFAULT_CAPTURE_STREAM_HANDSHAKE_TIMEOUT,
  ) -> camera_service_pb2.CaptureStreamResponse:
    """Starts a streaming capture.

    The image stream (`intrinsic_proto.perception.v1.CaptureResult` messages) is
    published on the topic returned by the first response. The stream continues
    until stop_capture_stream() is called.

    Args:
      camera_config: The camera config to use.
      sensor_ids: Optional. Request data only for the following sensor ids (i.e.
        transmit mask). Empty returns all sensor images.
      timeout: Optional. Maximum duration to wait for the initial
        CaptureStream() response containing the topic name (does not limit the
        lifetime of the stream). Defaults to 5 seconds.

    Returns:
      The first response from the capture stream containing the topic name on
      which images are published.

    Raises:
      ValueError: When the identifier in camera_config does not match the
        identifier this client was instantiated with, when timeout is not
        positive, or when the stream terminates without returning a response.
      RuntimeError: When a capture stream is already active on this client, or
        if startup fails unexpectedly.
      TimeoutError: When the initial stream response is not received within
        timeout.
      grpc.RpcError: A gRPC error occurred while starting the stream.
    """
    if camera_config.identifier != self.camera_identifier:
      raise ValueError(
          "The identifier in camera_config does not match the identifier this"
          " camera client was instantiated with."
      )
    if timeout <= datetime.timedelta(0):
      raise ValueError("timeout must be positive.")

    request = camera_service_pb2.CaptureRequest(
        camera_config=camera_config,
        sensor_ids=list(sensor_ids) if sensor_ids is not None else [],
    )

    first_response: futures.Future[camera_service_pb2.CaptureStreamResponse] = (
        futures.Future()
    )
    with self._capture_stream_lock:
      if self._capture_stream is not None:
        raise RuntimeError(
            "A capture stream is already active. Call stop_capture_stream()"
            " first."
        )
      stream = self._camera_stub.CaptureStream(iter([request]))
      thread = threading.Thread(
          target=_run_capture_stream,
          args=(stream, first_response),
          daemon=True,
      )
      started = False
      try:
        thread.start()
        started = True
      finally:
        if not started:
          stream.cancel()
      active_stream = _ActiveCaptureStream(call=stream, thread=thread)
      self._capture_stream = active_stream

    succeeded = False
    try:
      response = first_response.result(timeout=timeout.total_seconds())
      succeeded = True
      return response
    finally:
      if not succeeded:
        with self._capture_stream_lock:
          if self._capture_stream is active_stream:
            try:
              active_stream.call.cancel()
              if not self._is_finalizing():
                active_stream.thread.join(
                    timeout=_STREAM_STOP_JOIN_TIMEOUT_SECONDS
                )
            finally:
              self._capture_stream = None

  def stop_capture_stream(self) -> None:
    """Stops the streaming capture."""
    with self._capture_stream_lock:
      if self._capture_stream is None:
        return
      active_stream = self._capture_stream
      try:
        active_stream.call.cancel()
        if not self._is_finalizing():
          active_stream.thread.join()
      finally:
        self._capture_stream = None

  @error_handling.retry_on_grpc_unavailable
  def read_camera_setting_properties(
      self,
      name: str,
  ) -> camera_settings_pb2.CameraSettingProperties:
    """Read the properties of the setting.

    The function returns an error if the setting is not supported. If specific
    properties of a setting are not supported, they are not added to the result.
    The function only returns existing properties and triggers no errors for
    non-existing properties as these are optional to be implemented by the
    camera vendors.

    Args:
      name: The setting name. The setting name must be defined by the Standard
        Feature Naming Conventions (SFNC) which is part of the GenICam standard.

    Returns:
      A camera_settings_pb2.CameraSettingProperties with the requested setting
      properties.

    Raises:
      grpc.RpcError: A gRPC error occurred.
    """
    request = camera_service_pb2.ReadCameraSettingPropertiesRequest(
        camera_identifier=self.camera_identifier,
        name=name,
    )
    response = self._camera_stub.ReadCameraSettingProperties(request)
    return response.properties

  @error_handling.retry_on_grpc_unavailable
  def read_camera_setting(
      self,
      name: str,
  ) -> camera_settings_pb2.CameraSetting:
    """Reads and returns the current value of a specific setting from a camera.

    The function returns an error if the setting is not supported.

    Args:
      name: The setting name. The setting name must be defined by the Standard
        Feature Naming Conventions (SFNC) which is part of the GenICam standard.

    Returns:
      A camera_settings_pb2.CameraSetting with the requested setting value.

    Raises:
      grpc.RpcError: A gRPC error occurred.
    """
    request = camera_service_pb2.ReadCameraSettingRequest(
        camera_identifier=self.camera_identifier,
        name=name,
    )
    response = self._camera_stub.ReadCameraSetting(request)
    return response.setting

  @error_handling.retry_on_grpc_unavailable
  def update_camera_setting(
      self,
      setting: camera_settings_pb2.CameraSetting,
  ) -> None:
    """Update the value of a specific camera setting.

    The function returns an error if the setting is not supported.
    Note: When updating camera parameters, beware that the
    modifications will apply to all instances. I.e. it will also affect all
    other clients who are using the same camera.

    Args:
      setting: A camera_settings_pb2.CameraSetting with a value to update to.

    Raises:
      grpc.RpcError: A gRPC error occurred.
    """
    request = camera_service_pb2.UpdateCameraSettingRequest(
        camera_identifier=self.camera_identifier,
        setting=setting,
    )
    self._camera_stub.UpdateCameraSetting(request)
