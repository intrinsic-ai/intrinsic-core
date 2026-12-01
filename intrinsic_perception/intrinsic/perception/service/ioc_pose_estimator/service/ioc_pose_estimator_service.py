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

"""IOC Pose Estimator Service."""

import logging
from typing import Any
from typing import Protocol

from google.longrunning import operations_pb2
from google.longrunning import operations_pb2_grpc
from google.protobuf import message
from google.protobuf import text_format
from google.protobuf.empty_pb2 import Empty
import grpc
import numpy as np
from specification.protocol import open_inference_grpc_pb2_grpc

from intrinsic_perception.intrinsic.perception.service.ioc_pose_estimator.proto import ioc_service_config_pb2
from intrinsic_perception.intrinsic.perception.service.ioc_pose_estimator.util import keyed_rwlock
from intrinsic.assets import id_utils
from intrinsic.assets import interface_utils
from intrinsic.assets.dependencies import utils as dependency_utils
from intrinsic.assets.install import installed_assets_client
from intrinsic.assets.proto import id_pb2
from intrinsic.assets.proto import installed_assets_pb2
from intrinsic.assets.proto import installed_assets_pb2_grpc
from intrinsic.assets.proto.v1 import resolved_dependency_pb2
from intrinsic.perception.proto.v1 import image_buffer_pb2
from intrinsic.perception.proto.v1 import perception_model_pb2
from intrinsic.perception.proto.v1 import pose_estimation_service_pb2 as v1_pose_estimation_service_pb2
from intrinsic.perception.proto.v1 import pose_estimation_service_pb2_grpc as v1_pose_estimation_service_pb2_grpc
from intrinsic.perception.skills.multi_view import multi_view_pose_utils
from intrinsic.platform.pubsub.python import pubsub
from intrinsic.storage.content_addressable_storage.proto import cas_service_pb2_grpc
from intrinsic.util.grpc import interceptor

CAS_ADDRESS = (
    "content-addressable-storage.app-intrinsic-base.svc.cluster.local:9747"
)
_GRPC_OPTIONS = [
    ("grpc.max_receive_message_length", -1),
    ("grpc.max_send_message_length", -1),
    ("grpc.max_message_length", -1),
]


def _installed_assets_interface_uri() -> str:
  return (
      f"{interface_utils.GRPC_URI_PREFIX}"
      f"{installed_assets_pb2.DESCRIPTOR.services_by_name['InstalledAssets'].full_name}"
  )


def _operations_interface_uri() -> str:
  return (
      f"{interface_utils.GRPC_URI_PREFIX}"
      f"{operations_pb2.DESCRIPTOR.services_by_name['Operations'].full_name}"
  )


def _connect_to_inference_service(
    inference_service_dependency: resolved_dependency_pb2.ResolvedDependency,
) -> open_inference_grpc_pb2_grpc.GRPCInferenceServiceStub:
  """Connects to the ML inference service and stores stub for reuse."""
  logging.info("Connecting to ML inference service...")
  grpc_info = next(iter(inference_service_dependency.interfaces.values())).grpc
  inference_channel = grpc.intercept_channel(
      grpc.insecure_channel(
          grpc_info.connection.address, options=_GRPC_OPTIONS
      ),
      interceptor.HeaderAdderInterceptor(
          lambda: [(m.key, m.value) for m in grpc_info.connection.metadata]
      ),
  )
  inference_stub = open_inference_grpc_pb2_grpc.GRPCInferenceServiceStub(
      inference_channel
  )
  logging.info(
      "Connected to ML inference service at %s",
      grpc_info.connection.address,
  )
  return inference_stub


def _abort_on_rpc_error(
    context: grpc.ServicerContext, error: grpc.RpcError, prefix: str
) -> None:
  """Logs a downstream gRPC error and aborts with its status code."""
  code = (
      error.code() if callable(getattr(error, "code", None)) else None
  ) or grpc.StatusCode.UNKNOWN
  details = (
      error.details()
      if callable(getattr(error, "details", None))
      else str(error)
  )
  error_msg = f"{prefix}: {details}"
  logging.error(error_msg)
  context.abort(code, error_msg)


def _select_intensity_sensor(
    capture_result: Any, view_idx: int
) -> tuple[Any, np.ndarray]:
  """Selects one intensity sensor per view, preferring 3/4-ch RGB over 1-ch IR."""
  color_candidates = []
  mono_candidates = []

  for v in capture_result.sensor_images.values():
    if v.proto.buffer.pixel_type != image_buffer_pb2.PixelType.PIXEL_INTENSITY:
      continue
    if v.array.ndim not in (2, 3):
      raise ValueError(
          f"Got invalid image shape in view {view_idx}: {v.array.shape}"
      )
    arr = v.array[:, :, np.newaxis] if v.array.ndim == 2 else v.array
    if arr.shape[2] in (3, 4):
      color_candidates.append((v, arr))
    elif arr.shape[2] == 1:
      mono_candidates.append((v, arr))
    else:
      raise ValueError(
          f"Got image input of incompatible shape {arr.shape} in view"
          f" {view_idx}."
      )

  if len(color_candidates) > 1:
    raise ValueError(
        f"Multiple color intensity images found in view {view_idx}; expected"
        " at most one RGB image per view."
    )
  if len(color_candidates) == 1:
    return color_candidates[0]
  if len(mono_candidates) > 1:
    raise ValueError(
        f"Multiple monochrome intensity images found in view {view_idx};"
        " expected a single intensity image per view."
    )
  if len(mono_candidates) == 1:
    return mono_candidates[0]

  raise ValueError(
      f"Could not find a valid intensity image in view {view_idx}."
  )


def _extract_multi_view_rgb_intrinsics_and_extrinsics(
    request: v1_pose_estimation_service_pb2.RunPoseEstimationRequest,
    pubsub_instance: pubsub.PubSub,
) -> tuple[list[np.ndarray], list[np.ndarray], list[np.ndarray]]:
  """Extracts multi-view RGB images, intrinsics, and extrinsics (sensor_t_world).

  Args:
    request: The incoming RunPoseEstimationRequest.
    pubsub_instance: PubSub client used to fetch capture data stored in KV
      store.

  Returns:
    A tuple of (rgb_images, intrinsics, extrinsics).

  Raises:
    ValueError: If capture_data_list is not provided, has fewer than 2 views,
      has inconsistent image dimensions across views, or if any view is missing
      valid RGB, intrinsics, or extrinsics.
  """
  if not request.HasField("capture_data_list"):
    raise ValueError(
        "Multi-view pose estimation requires 'capture_data_list' with more"
        " than 1 view."
    )

  capture_results = multi_view_pose_utils.load_capture_results(
      request.capture_data_list.capture_data, pubsub_instance
  )
  if len(capture_results) <= 1:
    raise ValueError(
        "Multi-view pose estimation requires more than 1 capture result"
        f" in capture_data_list, but got {len(capture_results)}."
    )

  rgb_images: list[np.ndarray] = []
  intrinsics: list[np.ndarray] = []
  extrinsics: list[np.ndarray] = []
  expected_hw: tuple[int, int] | None = None

  for view_idx, capture_result in enumerate(capture_results):
    v, arr = _select_intensity_sensor(capture_result, view_idx)
    if arr.dtype != np.uint8:
      raise ValueError(
          f"Expected uint8 intensity image in view {view_idx}, got {arr.dtype}."
      )
    if arr.shape[0] == 0 or arr.shape[1] == 0:
      raise ValueError(
          f"Got empty image dimensions {arr.shape[:2]} in view {view_idx}."
      )
    if arr.shape[2] == 1:
      rgb_img = np.repeat(arr, 3, axis=-1)
    elif arr.shape[2] == 3:
      rgb_img = arr
    else:
      rgb_img = arr[:, :, :3]

    if expected_hw is None:
      expected_hw = rgb_img.shape[:2]
    elif rgb_img.shape[:2] != expected_hw:
      raise ValueError(
          "Inconsistent image dimensions across views: view 0 has"
          f" (H, W)={expected_hw}, but view {view_idx} has"
          f" {rgb_img.shape[:2]}."
      )

    if v.intrinsic_matrix is None:
      raise ValueError(
          f"Missing camera intrinsic matrix for RGB image in view {view_idx}."
      )
    intrinsic_matrix = np.asarray(v.intrinsic_matrix, dtype=np.float32)
    if (
        intrinsic_matrix.shape != (3, 3)
        or not np.all(np.isfinite(intrinsic_matrix))
        or intrinsic_matrix[0, 0] <= 0
        or intrinsic_matrix[1, 1] <= 0
    ):
      raise ValueError(
          f"Invalid camera intrinsic matrix in view {view_idx}: expected finite"
          " (3, 3) matrix with positive focal lengths, got"
          f" {intrinsic_matrix}."
      )

    if getattr(v, "world_t_sensor", None) is None:
      raise ValueError(
          f"Missing world_t_sensor camera pose in view {view_idx}."
      )
    extrinsic_matrix = v.world_t_sensor.inverse().matrix4x4().astype(np.float32)
    if not np.all(np.isfinite(extrinsic_matrix)):
      raise ValueError(
          f"Non-finite camera extrinsic matrix in view {view_idx}."
      )

    rgb_images.append(rgb_img)
    intrinsics.append(intrinsic_matrix)
    extrinsics.append(extrinsic_matrix)

  return rgb_images, intrinsics, extrinsics


class _PoseEstimatorModel(Protocol):
  """Protocol for pose estimator model backends that cache per-object state."""

  def evict_object(self, object_name: str) -> None:
    """Evicts any cached state associated with object_name."""


class IocPoseEstimatorService(
    v1_pose_estimation_service_pb2_grpc.PoseEstimationServiceServicer,
):
  """Implementation of the IOC Pose Estimator Service."""

  def __init__(
      self,
      config: ioc_service_config_pb2.IocPoseEstimatorServiceConfig,
      pubsub_client: pubsub.PubSub | None = None,
  ):
    """Initializes the IocPoseEstimatorService.

    Args:
      config: Initial IocPoseEstimatorServiceConfig.
      pubsub_client: Optional PubSub client; creates a new instance if omitted.
    """
    self._config = config

    installed_assets_channel, operations_channel = (
        dependency_utils.connect_many_with_runtime_asset_fallback_for_asset_migration_only(
            self._config.intrinsic_runtime,
            [
                _installed_assets_interface_uri(),
                _operations_interface_uri(),
            ],
            grpc_options=_GRPC_OPTIONS,
        )
    )
    self._assets_client = installed_assets_client.InstalledAssetsClient(
        installed_assets_pb2_grpc.InstalledAssetsStub(installed_assets_channel),
        operations_pb2_grpc.OperationsStub(operations_channel),
    )
    cas_channel = grpc.insecure_channel(CAS_ADDRESS, options=_GRPC_OPTIONS)
    self._cas_stub = cas_service_pb2_grpc.ContentAddressableStorageServiceStub(
        cas_channel
    )

    if not self._config.HasField("inference_service"):
      raise ValueError(
          "inference_service dependency must be specified in the service"
          " config."
      )
    logging.info("connecting to inference service")
    self._inference_stub = _connect_to_inference_service(
        self._config.inference_service
    )
    self._pubsub = (
        pubsub_client if pubsub_client is not None else pubsub.PubSub()
    )

    self._object_locks = keyed_rwlock.KeyedReadWriteLock[str]()
    self._models: list[_PoseEstimatorModel] = []

    logging.info(
        "IocPoseEstimatorService initialized with config: %s",
        text_format.MessageToString(self._config),
    )

  def _get_perception_model(
      self, asset_id: id_pb2.Id
  ) -> perception_model_pb2.PerceptionModel:
    """Fetches and unpacks the PerceptionModel proto for the given asset."""
    installed_asset = self._assets_client.get_installed_asset(asset_id)

    if not installed_asset.deployment_data.HasField("data"):
      raise ValueError(
          f"Installed asset '{id_utils.id_from_proto(asset_id)}' does not"
          " contain deployment data."
      )

    perception_model = perception_model_pb2.PerceptionModel()
    try:
      unpacked = installed_asset.deployment_data.data.data.data.Unpack(
          perception_model
      )
    except message.DecodeError as e:
      raise ValueError(
          "Failed to unpack perception model from pose estimator data asset:"
          f" {e}"
      ) from e
    if not unpacked:
      raise ValueError(
          "Failed to unpack perception model from pose estimator data asset."
      )
    return perception_model

  def RunPoseEstimation(
      self,
      request: v1_pose_estimation_service_pb2.RunPoseEstimationRequest,
      context: grpc.ServicerContext,
  ) -> v1_pose_estimation_service_pb2.RunPoseEstimationResponse:
    logging.info("RunPoseEstimation called")

    if not request.HasField("asset_id"):
      error_msg = "RunPoseEstimationRequest must include a populated asset_id."
      logging.error(error_msg)
      context.abort(grpc.StatusCode.INVALID_ARGUMENT, error_msg)

    try:
      object_name = id_utils.id_from_proto(request.asset_id)
    except id_utils.IdValidationError as e:
      error_msg = f"Invalid asset_id in RunPoseEstimationRequest: {e}"
      logging.error(error_msg)
      context.abort(grpc.StatusCode.INVALID_ARGUMENT, error_msg)

    with self._object_locks.read(object_name):
      try:
        perception_model = self._get_perception_model(request.asset_id)
      except ValueError as e:
        logging.error("Failed loading asset %s: %s", object_name, e)
        context.abort(grpc.StatusCode.INVALID_ARGUMENT, str(e))
      except grpc.RpcError as e:
        _abort_on_rpc_error(context, e, f"Failed loading asset '{object_name}'")

      del perception_model

      error_msg = "No pose estimation model configured."
      logging.error(error_msg)
      context.abort(grpc.StatusCode.UNIMPLEMENTED, error_msg)

  def DeletePoseEstimation(
      self,
      request: v1_pose_estimation_service_pb2.DeletePoseEstimationRequest,
      context: grpc.ServicerContext,
  ) -> Empty:
    logging.info("DeletePoseEstimation called")

    if not request.HasField("asset_id"):
      error_msg = (
          "DeletePoseEstimationRequest must include a populated asset_id."
      )
      logging.error(error_msg)
      context.abort(grpc.StatusCode.INVALID_ARGUMENT, error_msg)

    try:
      object_name = id_utils.id_from_proto(request.asset_id)
    except id_utils.IdValidationError as e:
      error_msg = f"Invalid asset_id in DeletePoseEstimationRequest: {e}"
      logging.error(error_msg)
      context.abort(grpc.StatusCode.INVALID_ARGUMENT, error_msg)
    with self._object_locks.write(object_name):
      for model in self._models:
        model.evict_object(object_name)

    return Empty()
