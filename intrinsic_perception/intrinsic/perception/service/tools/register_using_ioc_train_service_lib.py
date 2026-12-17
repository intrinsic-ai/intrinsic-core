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

"""Library helpers for registering pose estimator models via TrainService."""

from absl import logging
from google.longrunning import operations_pb2

from intrinsic_perception.intrinsic.perception.service.ioc_train_service.proto import ioc_pose_estimator_params_pb2
from intrinsic.assets import id_utils
from intrinsic.assets.proto import id_pb2
from intrinsic.assets.proto import installed_assets_pb2
from intrinsic.assets.proto import installed_assets_pb2_grpc
from intrinsic.assets.proto import view_pb2
from intrinsic.perception.proto.v1 import pose_estimation_config_pb2
from intrinsic.perception.proto.v1 import pose_range_pb2
from intrinsic.perception.proto.v1 import target_pb2
from intrinsic.perception.proto.v1 import train_service_pb2
from intrinsic.perception.proto.v1 import train_service_pb2_grpc
from intrinsic.scene.proto.v1 import scene_object_pb2

_VERSION = "0.0.1"


def get_create_training_job_request(
    scene_object: scene_object_pb2.SceneObject,
    part_name: str,
    pose_estimator_id: str,
    confidence_threshold: float | None = None,
    visibility_threshold: float | None = None,
    text_prompt: str | None = None,
    min_distance: float = 0.5,
    max_distance: float = 1.5,
    pipeline_type: str = "foundation_pose",
) -> train_service_pb2.CreateTrainingJobRequest:
  """Returns a CreateTrainingJobRequest for a custom pose estimator.

  Args:
    scene_object: SceneObject proto defining the target geometry.
    part_name: Target part identifier string.
    pose_estimator_id: Full ID of the pose estimator asset (e.g., 'package.name').
    confidence_threshold: Optional minimum confidence / detection score threshold.
    visibility_threshold: Optional minimum visibility threshold.
    text_prompt: Optional text prompt for SAM 3 zero-shot segmentation.
    min_distance: Minimum camera distance in meters.
    max_distance: Maximum camera distance in meters.
    pipeline_type: Pipeline type ('foundation_pose').

  Returns:
    Configured CreateTrainingJobRequest proto.

  Raises:
    id_utils.IdValidationError: If pose_estimator_id is not a valid
      '<package>.<name>' asset ID.
    ValueError: If pipeline_type is unsupported.
  """
  pose_estimation_config = pose_estimation_config_pb2.PoseEstimationConfig()

  target = target_pb2.Target(
      id=part_name,
      scene_object=scene_object,
      pose_range=pose_range_pb2.PoseRange(
          min_distance=min_distance,
          max_distance=max_distance,
      ),
  )
  pose_estimation_config.targets.append(target)

  if pipeline_type == "foundation_pose":
    params = ioc_pose_estimator_params_pb2.FoundationPoseEstimatorParams()
    if confidence_threshold is not None:
      params.confidence_threshold = confidence_threshold
    if visibility_threshold is not None:
      params.visibility_threshold = visibility_threshold
    if text_prompt is not None:
      params.text_prompt = text_prompt
  else:
    raise ValueError(f"Unsupported pipeline_type: {pipeline_type!r}")

  pose_estimation_config.inference_params.Pack(params)

  package = id_utils.package_from(pose_estimator_id)
  name = id_utils.name_from(pose_estimator_id)

  create_training_job_request = train_service_pb2.CreateTrainingJobRequest(
      pose_estimation_config=pose_estimation_config,
      pose_estimator_type=train_service_pb2.PoseEstimatorType.POSE_ESTIMATOR_TYPE_UNSPECIFIED,
      asset_metadata=train_service_pb2.AssetMetadata(
          asset_name=name,
          id_version=id_pb2.IdVersion(
              id=id_pb2.Id(package=package, name=name), version=_VERSION
          ),
      ),
  )
  return create_training_job_request


def get_scene_object(
    installed_assets_stub: installed_assets_pb2_grpc.InstalledAssetsStub,
    package_name: str,
    scene_object_name: str,
) -> scene_object_pb2.SceneObject:
  """Returns the scene object for the given package and name.

  Args:
    installed_assets_stub: gRPC stub for the InstalledAssets service.
    package_name: Package name of the asset.
    scene_object_name: Name of the scene object asset.

  Returns:
    The unpacked SceneObject proto from the installed asset deployment data.

  Raises:
    grpc.RpcError: If fetching the installed asset fails.
  """
  installed_asset = installed_assets_stub.GetInstalledAsset(
      installed_assets_pb2.GetInstalledAssetRequest(
          id=id_pb2.Id(
              package=package_name,
              name=scene_object_name,
          ),
          view=view_pb2.AssetViewType.ASSET_VIEW_TYPE_FULL,
      )
  )
  scene_object = (
      installed_asset.deployment_data.scene_object.manifest.assets.scene_object_model
  )
  return scene_object


def training_job_completed(
    training_job_name: str,
    train_service_stub: train_service_pb2_grpc.TrainServiceServicer,
) -> bool:
  """Checks whether a training job operation has completed.

  Args:
    training_job_name: The operation name of the training job.
    train_service_stub: TrainService servicer.

  Returns:
    True if the training job is done and succeeded, False if still running.

  Raises:
    RuntimeError: If the training job completed with an error.
  """
  operation_response = train_service_stub.GetTrainingJob(
      operations_pb2.GetOperationRequest(name=training_job_name)
  )
  if operation_response.done:
    if operation_response.HasField("error"):
      raise RuntimeError(
          f"[FAILED] - Training job {training_job_name} failed with error:"
          f" {operation_response.error}"
      )
    else:
      logging.info("Training job %s completed successfully.", training_job_name)
      return True
  return False


def save_pose_estimator(
    training_job_name: str,
    pose_estimator_name: str,
    package_name: str,
    train_service_stub: train_service_pb2_grpc.TrainServiceServicer,
) -> train_service_pb2.SaveTrainingJobResponse:
  """Saves the pose estimator as an asset.

  Args:
    training_job_name: Operation name of the completed training job.
    pose_estimator_name: Name to assign to the saved pose estimator asset.
    package_name: Package name to assign to the saved pose estimator asset.
    train_service_stub: TrainService servicer.

  Returns:
    The SaveTrainingJobResponse proto from the service.

  Raises:
    ValueError: If the asset ID is invalid or the training job is not found.
    grpc.RpcError: If uploading the saved pose estimator asset fails.
  """
  save_training_job_request = train_service_pb2.SaveTrainingJobRequest(
      name=training_job_name,
      asset_id=id_pb2.Id(
          package=package_name,
          name=pose_estimator_name,
      ),
  )
  response = train_service_stub.SaveTrainingJob(save_training_job_request)
  logging.info("Saved pose estimator %s.", pose_estimator_name)
  return response


def delete_training_job(
    training_job_name: str,
    train_service_stub: train_service_pb2_grpc.TrainServiceServicer,
) -> None:
  """Deletes a training job operation to clean up resources on the train service.

  Args:
    training_job_name: Operation name of the training job.
    train_service_stub: TrainService servicer.

  Raises:
    ValueError: If training_job_name is empty.
  """
  delete_training_job_request = operations_pb2.DeleteOperationRequest(
      name=training_job_name
  )
  train_service_stub.DeleteTrainingJob(delete_training_job_request)
  logging.info("Deleted training job %s.", training_job_name)
