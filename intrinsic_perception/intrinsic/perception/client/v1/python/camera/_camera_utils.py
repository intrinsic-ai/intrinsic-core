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

"""Camera misc helper methods."""

from __future__ import annotations

from typing import Optional

from google.protobuf import message
import grpc
import numpy as np

from intrinsic.perception.proto.v1 import camera_config_pb2
from intrinsic.perception.proto.v1 import dimensions_pb2
from intrinsic.perception.proto.v1 import distortion_params_pb2
from intrinsic.perception.proto.v1 import intrinsic_params_pb2
from intrinsic.resources.proto import resource_handle_pb2
from intrinsic.skills.python import proto_utils

CAMERA_RESOURCE_CAPABILITY = "CameraConfig"


def extract_identifier(config: camera_config_pb2.CameraConfig) -> Optional[str]:
  """Extract the camera identifier from the camera config."""
  # extract device_id from oneof
  identifier = config.identifier
  camera_driver = identifier.WhichOneof("drivers")
  if camera_driver == "genicam":
    return identifier.genicam.device_id
  elif camera_driver == "ros":
    return identifier.ros.device_id
  elif camera_driver == "fake_genicam":
    return "fake_genicam"
  else:
    return None


def extract_dimensions(
    dimensions: dimensions_pb2.Dimensions,
) -> tuple[int, int]:
  """Extract dimensions into a tuple."""
  # TODO(timflichy): would it be expected in the same order as shape?
  return (dimensions.cols, dimensions.rows)


def extract_intrinsic_dimensions(
    ip: intrinsic_params_pb2.IntrinsicParams,
) -> tuple[int, int]:
  """Extract dimensions from intrinsic params into a tuple."""
  return extract_dimensions(ip.dimensions)


def extract_intrinsic_matrix(
    ip: intrinsic_params_pb2.IntrinsicParams,
) -> np.ndarray:
  """Extract intrinsic matrix from intrinsic params as a numpy array."""
  return np.array([
      [ip.focal_length_x, 0, ip.principal_point_x],
      [0, ip.focal_length_y, ip.principal_point_y],
      [0, 0, 1],
  ])


def extract_distortion_params(
    dp: distortion_params_pb2.DistortionParams,
) -> np.ndarray:
  """Extract distortion parameters from distortion params as a numpy array."""
  params = [dp.k1, dp.k2, dp.p1, dp.p2]
  if any(dp.HasField(f) for f in ["tx", "ty"]):
    params.extend(
        [dp.k3, dp.k4, dp.k5, dp.k6, dp.s4, dp.s3, dp.s2, dp.s1, dp.tx, dp.ty]
    )
  elif any(dp.HasField(f) for f in ["s4", "s3", "s2", "s1"]):
    params.extend([dp.k3, dp.k4, dp.k5, dp.k6, dp.s4, dp.s3, dp.s2, dp.s1])
  elif any(dp.HasField(f) for f in ["k6", "k5", "k4"]):
    params.extend([dp.k3, dp.k4, dp.k5, dp.k6])
  elif dp.HasField("k3"):
    params.append(dp.k3)
  return np.array(params)


def unpack_camera_config(
    resource_handle: resource_handle_pb2.ResourceHandle,
) -> camera_config_pb2.CameraConfig:
  """Returns the camera config from a resource handle.

  Args:
    resource_handle: Resource handle to unpack the `CameraConfig` from.

  Returns:
    The unpacked `CameraConfig`.

  Raises:
    RuntimeError: If the `CameraConfig` capability is absent, has an empty or
      mismatched `Any` type, or cannot be decoded.
  """
  config = resource_handle.resource_data.get(CAMERA_RESOURCE_CAPABILITY)
  if config is None:
    raise RuntimeError(
        "Could not parse camera config from resource handle:"
        f" {resource_handle.name}."
    )
  try:
    return proto_utils.unpack_any(
        config.contents, camera_config_pb2.CameraConfig()
    )
  except (TypeError, message.DecodeError) as e:
    raise RuntimeError(
        "Could not parse camera config from resource handle:"
        f" {resource_handle.name}."
    ) from e


def initialize_camera_grpc_channel(
    resource_handle: resource_handle_pb2.ResourceHandle,
    channel_creds: Optional[grpc.ChannelCredentials] = None,
) -> grpc.Channel:
  """Initializes a gRPC channel to the camera service."""
  # use unlimited message size for receiving images (e.g. -1)
  options = [("grpc.max_receive_message_length", -1)]
  grpc_info = resource_handle.connection_info.grpc
  if channel_creds is not None:
    channel = grpc.secure_channel(
        grpc_info.address, channel_creds, options=options
    )
  else:
    channel = grpc.insecure_channel(grpc_info.address, options=options)
  return channel
