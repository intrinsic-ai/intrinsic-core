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

"""CLI tool to register and sideload IOC pose estimator models using the IOC Train Service."""

import time
from typing import Sequence

from absl import app
from absl import flags
import grpc

from intrinsic_perception.intrinsic.perception.service.ioc_train_service.service import ioc_train_service
from intrinsic_perception.intrinsic.perception.service.tools import register_using_ioc_train_service_lib
from intrinsic.assets import id_utils
from intrinsic.assets.proto import installed_assets_pb2_grpc
from intrinsic.solutions import deployments

_ADDRESS = flags.DEFINE_string(
    "address",
    None,
    help="Direct cluster/ingress address (e.g. 'localhost:1234').",
)
_CLUSTER = flags.DEFINE_string(
    "cluster",
    None,
    help="Target cluster name.",
)
_ORG = flags.DEFINE_string(
    "org",
    None,
    help="Target organization name.",
)
_SCENE_OBJECT_ID = flags.DEFINE_string(
    "scene_object_id",
    None,
    help=(
        "Asset ID of the scene object (e.g., 'ai.intrinsic.new_object' or"
        " 'new_object')."
    ),
    required=True,
)
_POSE_ESTIMATOR_ID = flags.DEFINE_string(
    "pose_estimator_id",
    None,
    help=(
        "Asset ID of the pose estimator. Needs to be a valid id, that follows"
        " the format <package>.<name>, for example ai.intrinsic.pose_estimator"
    ),
    required=True,
)
_CONFIDENCE_THRESHOLD = flags.DEFINE_float(
    "confidence_threshold",
    0.6,
    help="Optional confidence / detection score threshold for the detector.",
)
_VISIBILITY_THRESHOLD = flags.DEFINE_float(
    "visibility_threshold",
    0.6,
    help="Optional visibility threshold for detected objects.",
)
_TEXT_PROMPT = flags.DEFINE_string(
    "text_prompt",
    None,
    help="Optional text prompt for SAM 3 zero-shot instance segmentation.",
)
_PIPELINE_TYPE = flags.DEFINE_enum(
    "pipeline_type",
    "foundation_pose",
    [
        "foundation_pose",
    ],
    help="Pose estimation pipeline type ('foundation_pose').",
)
_MIN_DISTANCE = flags.DEFINE_float(
    "min_distance",
    0.3,
    help="Minimum camera distance in meters for Target.pose_range.",
)
_MAX_DISTANCE = flags.DEFINE_float(
    "max_distance",
    1.2,
    help="Maximum camera distance in meters for Target.pose_range.",
)

FLAGS = flags.FLAGS


def main(argv: Sequence[str]) -> None:
  """Main CLI execution flow for registering a pose estimator using IOC train service.

  Args:
    argv: Command line arguments.
  """
  del argv

  address = _ADDRESS.value
  cluster_name = _CLUSTER.value
  org_name = _ORG.value

  if not id_utils.is_id(_POSE_ESTIMATOR_ID.value):
    raise ValueError("invalid pose estimator id passed")
  if not id_utils.is_id(_SCENE_OBJECT_ID.value):
    raise ValueError("invalid pose scene object id passed")

  package_name = id_utils.package_from(_POSE_ESTIMATOR_ID.value)
  pose_estimator_name = id_utils.name_from(_POSE_ESTIMATOR_ID.value)

  scene_object_package = id_utils.package_from(_SCENE_OBJECT_ID.value)
  scene_object_name = id_utils.name_from(_SCENE_OBJECT_ID.value)

  if address:
    if org_name or cluster_name:
      raise ValueError(
          "When --address is specified, --org and --cluster must not be set."
      )
    print(f"Connecting to address {address}...")
    solution = deployments.connect(address=address)
  elif org_name and cluster_name:
    print(f"Connecting to cluster {cluster_name} ({org_name})...")
    solution = deployments.connect(org=org_name, cluster=cluster_name)
  else:
    raise ValueError(
        "Either --address or both --org and --cluster must be provided."
    )
  print("Successfully connected to solutions SDK!")

  # 1. Connect to cluster for Assets
  installed_assets_stub = installed_assets_pb2_grpc.InstalledAssetsStub(
      solution.grpc_channel
  )

  # 2. Use IocTrainService to register and sideload the Pose Estimator into cluster assets
  train_service_stub = ioc_train_service.IocTrainService(
      assets_stub=installed_assets_stub
  )

  print(
      f"Fetching scene object metadata for {package_name}.{scene_object_name}"
      " from cluster..."
  )
  try:
    scene_object = register_using_ioc_train_service_lib.get_scene_object(
        installed_assets_stub=installed_assets_stub,
        package_name=scene_object_package,
        scene_object_name=scene_object_name,
    )
  except grpc.RpcError as e:
    print(
        "Failed to fetch scene object"
        f" '{scene_object_package}.{scene_object_name}': {e}"
    )
    return

  print(
      "Submitting training job to generate Pose Estimator:"
      f" {pose_estimator_name} (pipeline: {_PIPELINE_TYPE.value}, conf:"
      f" {_CONFIDENCE_THRESHOLD.value}, vis: {_VISIBILITY_THRESHOLD.value},"
      f" prompt: {_TEXT_PROMPT.value!r})"
  )
  create_training_job_request = (
      register_using_ioc_train_service_lib.get_create_training_job_request(
          scene_object=scene_object,
          part_name=scene_object_name,
          pose_estimator_id=_POSE_ESTIMATOR_ID.value,
          confidence_threshold=_CONFIDENCE_THRESHOLD.value,
          visibility_threshold=_VISIBILITY_THRESHOLD.value,
          text_prompt=_TEXT_PROMPT.value,
          min_distance=_MIN_DISTANCE.value,
          max_distance=_MAX_DISTANCE.value,
          pipeline_type=_PIPELINE_TYPE.value,
      )
  )

  try:
    create_job_response = train_service_stub.CreateTrainingJob(
        create_training_job_request
    )
    print(f"Training Job started! Operation ID: {create_job_response.name}")
    if create_job_response.name.startswith("operations/ioc-train-"):
      print("[SUCCESS] Verified intercepted by our running IOC TrainService!")
    else:
      print(
          "[WARNING] Training job operation name of unknown format (Operation:"
          f" {create_job_response.name}). Are you talking to the right train"
          " service?"
      )
  except grpc.RpcError as e:
    print(f"Failed to start training: {e}")
    return

  print("Polling for training completion...")
  while True:
    try:
      is_done = register_using_ioc_train_service_lib.training_job_completed(
          create_job_response.name, train_service_stub
      )
      if is_done:
        break
    except grpc.RpcError as e:
      print(f"Failed getting job status: {e}")
    time.sleep(1.0)

  print("Training finished! Triggering saving routine on ioc_train_service...")
  register_using_ioc_train_service_lib.save_pose_estimator(
      training_job_name=create_job_response.name,
      pose_estimator_name=pose_estimator_name,
      package_name=package_name,
      train_service_stub=train_service_stub,
  )

  print("Cleaning up training job operation...")
  register_using_ioc_train_service_lib.delete_training_job(
      training_job_name=create_job_response.name,
      train_service_stub=train_service_stub,
  )
  print(f"Complete! Pose estimator {package_name}.{pose_estimator_name} saved.")


if __name__ == "__main__":
  app.run(main)
