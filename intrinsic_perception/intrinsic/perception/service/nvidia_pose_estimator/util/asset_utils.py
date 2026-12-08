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

"""Target asset resolution utilities for NVIDIA Pose Estimator.

Extracts per-target SAM 3 text prompts, confidence thresholds
(`FoundationPoseEstimatorParams`), and CAD meshes (`.ply`, `.obj`, `.glb`,
`.gltf`, `.stl`) from installed `PerceptionModel` Data assets in CAS, applying
any `target_t_mesh` transform, exporting normalized `.ply` files to local
storage, and caching results by asset ID.

cad_hash identifies a converted CAD model, so a caller can tell whether a
re-registered asset changed it. The stateful cache lives in asset_cache.
"""

from __future__ import annotations

import dataclasses
import hashlib
import io
import logging
import os
from pathlib import Path
from typing import cast

import grpc
import numpy as np
import trimesh

from intrinsic_perception.intrinsic.perception.service.ioc_train_service.proto import ioc_pose_estimator_params_pb2
from intrinsic_perception.intrinsic.perception.service.nvidia_pose_estimator.util import model_asset_utils
from intrinsic.assets import id_utils
from intrinsic.assets.install import installed_assets_client
from intrinsic.assets.proto import id_pb2
from intrinsic.assets.proto import installed_assets_pb2
from intrinsic.assets.proto import view_pb2
from intrinsic.perception.proto.v1 import perception_model_pb2
from intrinsic.storage.content_addressable_storage.proto import cas_service_pb2_grpc
from intrinsic.storage.content_addressable_storage.python import client_helpers

_CAD_EXTENSIONS = (".glb", ".gltf", ".obj", ".ply", ".stl")
_DEFAULT_CAD_OUTPUT_DIR = Path("/tmp/cad_models")


@dataclasses.dataclass(frozen=True)
class CadDigest:
  """Identifies a converted CAD model from an installed asset.

  Attributes:
    hash: SHA-256 hex digest of the inputs that produce the converted .ply.
    source: CAS reference of the CAD file, for logs.
  """

  hash: str
  source: str


def extract_prompt_from_installed_asset(
    installed_asset: installed_assets_pb2.InstalledAsset,
) -> tuple[str | None, float | None]:
  """Extracts (text_prompt, confidence_threshold) from an InstalledAsset proto.

  Args:
    installed_asset: The installed data asset holding a PerceptionModel.

  Returns:
    The text prompt and confidence threshold (see extract_prompt), each None
    when the asset does not carry a PerceptionModel.
  """
  try:
    perception_model = model_asset_utils.unpack_perception_model(
        installed_asset
    )
  except model_asset_utils.ModelAssetError:
    return None, None
  return extract_prompt(perception_model)


def extract_prompt(
    perception_model: perception_model_pb2.PerceptionModel,
) -> tuple[str | None, float | None]:
  """Extracts (text_prompt, confidence_threshold) from a PerceptionModel.

  Reads FoundationPoseEstimatorParams from pose_estimation_config.inference_params.
  This is shared across pose estimators whose assets may carry different (or
  no) inference params, so a missing or mismatched payload is not an error.

  Args:
    perception_model: The pose estimator's PerceptionModel.

  Returns:
    The configured text prompt and confidence threshold, each None when the
    model does not set them or does not carry FoundationPoseEstimatorParams.
  """
  if not perception_model.HasField("pose_estimation_config"):
    return None, None

  pose_cfg = perception_model.pose_estimation_config
  if not pose_cfg.HasField("inference_params"):
    return None, None

  params = ioc_pose_estimator_params_pb2.FoundationPoseEstimatorParams()
  if not pose_cfg.inference_params.Unpack(params):
    return None, None

  text_prompt = (
      params.text_prompt if params.HasField("text_prompt") else None
  ) or None
  conf_thresh = (
      round(float(params.confidence_threshold), 6)
      if params.HasField("confidence_threshold")
      else None
  )
  return text_prompt, conf_thresh


def resolve_prompt(  # pylint: disable=dangerous-default-value
    asset_id: id_pb2.Id | None = None,
    assets_client: installed_assets_client.InstalledAssetsClient | None = None,
    prompt_cache: dict[str, tuple[str | None, float | None]] = {},
) -> tuple[str | None, float | None]:
  """Resolves (text_prompt, confidence_threshold) from the installed asset.

  Args:
    asset_id: Id of the pose estimator data asset.
    assets_client: Client used to fetch the installed asset.
    prompt_cache: Results cached by asset id string.

  Returns:
    The text prompt and confidence threshold, each None when unavailable.

  Raises:
    id_utils.IdValidationError: If asset_id is set but malformed.
  """
  if asset_id is None or not asset_id.name:
    return None, None
  cache_key = id_utils.id_from_proto(asset_id)

  if cache_key in prompt_cache:
    return prompt_cache[cache_key]

  # The client is unset outside of a solution (e.g. local runs), in which case
  # the caller falls back to its configured defaults.
  if assets_client is None:
    return None, None

  try:
    installed_asset = assets_client.get_installed_asset(
        asset_id, view=view_pb2.AssetViewType.ASSET_VIEW_TYPE_FULL
    )
  except grpc.RpcError as e:
    logging.debug("Could not retrieve asset '%s': %s", cache_key, e)
    return None, None

  result = extract_prompt_from_installed_asset(installed_asset)
  logging.info(
      "Found text_prompt '%s' and confidence threshold %s from data asset '%s'",
      result[0],
      result[1],
      cache_key,
  )
  prompt_cache[cache_key] = result
  return result


def fetch_installed_asset(
    asset_id: id_pb2.Id,
    assets_client: installed_assets_client.InstalledAssetsClient | None,
) -> installed_assets_pb2.InstalledAsset | None:
  """Fetches the installed asset with the FULL view, including its payload.

  The client already retries while the registry is unavailable, so any error
  other than NOT_FOUND is final and propagates.

  Args:
    asset_id: Id of the pose estimator data asset.
    assets_client: Client used to fetch the installed asset.

  Returns:
    The installed asset, or None without a client (outside of a solution) or
    if the asset is not installed.

  Raises:
    grpc.RpcError: If the registry fails otherwise, e.g. stays unavailable.
  """
  if assets_client is None:
    return None
  try:
    return assets_client.get_installed_asset(
        asset_id, view=view_pb2.AssetViewType.ASSET_VIEW_TYPE_FULL
    )
  except grpc.RpcError as e:
    if cast(grpc.Call, e).code() != grpc.StatusCode.NOT_FOUND:
      raise
    logging.info(
        "Asset '%s.%s' is not installed.", asset_id.package, asset_id.name
    )
    return None


def _extract_target_transform(
    perception_model: perception_model_pb2.PerceptionModel,
) -> np.ndarray | None:
  """Extracts optional 4x4 target_t_mesh transform from PoseEstimationConfig."""
  if not perception_model.HasField("pose_estimation_config"):
    return None
  for t in perception_model.pose_estimation_config.targets:
    if t.HasField("mesh") and t.mesh.HasField("target_t_mesh"):
      ttm = t.mesh.target_t_mesh
      if len(ttm.linear.values) not in (0, 9):
        raise ValueError(
            "target_t_mesh.linear must have 0 or 9 values, got"
            f" {len(ttm.linear.values)}."
        )
      mat = np.eye(4, dtype=np.float64)
      if len(ttm.linear.values) == 9:
        mat[:3, :3] = np.array(ttm.linear.values, dtype=np.float64).reshape(
            (3, 3), order="F"
        )
      mat[0, 3] = ttm.translation.x
      mat[1, 3] = ttm.translation.y
      mat[2, 3] = ttm.translation.z
      return mat
  return None


def _find_cad_reference(
    perception_model: perception_model_pb2.PerceptionModel,
) -> tuple[str, str] | None:
  """Returns (cas_uri, filename) of the model's CAD file, or None."""
  data_refs = perception_model.data_references
  # Prefer the mesh named by target.mesh.filename (which target_t_mesh applies
  # to) before falling back to the first CAD entry by sorted file name.
  if perception_model.HasField("pose_estimation_config"):
    for target in perception_model.pose_estimation_config.targets:
      if target.HasField("mesh") and target.mesh.filename:
        filename = target.mesh.filename
        if (
            filename.lower().endswith(_CAD_EXTENSIONS)
            and filename in data_refs
            and data_refs[filename].reference
        ):
          return data_refs[filename].reference, filename
  for path, ref_data in sorted(data_refs.items()):
    if path.lower().endswith(_CAD_EXTENSIONS) and ref_data.reference:
      return ref_data.reference, path
  return None


def cad_hash(
    perception_model: perception_model_pb2.PerceptionModel,
) -> CadDigest | None:
  """Returns the digest identifying a model's converted CAD model.

  The converted .ply depends on three things, so the hash is the sha256 hex
  digest of all of them:
  - the CAD file's CAS reference, itself a content hash of the CAD bytes;
  - its file type, which decides how the bytes are parsed; and
  - the model's target_t_mesh, which is applied to the mesh before export.

  Re-registering an asset with only a new prompt or confidence threshold
  keeps its hash, so its CAD model is not reloaded.

  Args:
    perception_model: The pose estimator's PerceptionModel.

  Returns:
    A CadDigest with the SHA-256 hex digest and CAS reference, or None if the
    model has no CAD file.
  """
  cad_ref = _find_cad_reference(perception_model)
  if cad_ref is None:
    return None
  cad_uri, cad_path_str = cad_ref
  file_type = os.path.splitext(cad_path_str)[1].lower()
  digest = hashlib.sha256(f"{cad_uri}\n{file_type}\n".encode())
  target_transform = _extract_target_transform(perception_model)
  if target_transform is not None:
    digest.update(target_transform.tobytes())
  return CadDigest(hash=digest.hexdigest(), source=cad_uri)


def find_local_cad(asset_key: str, out_dir: Path) -> Path | None:
  """Finds a manually placed CAD file for an asset, if any.

  For an asset without a CAD file in CAS, e.g. outside of a solution or when
  it is not installed. Looks for <out_dir>/<asset_key>.ply, then .obj.

  Args:
    asset_key: The asset's "package.name".
    out_dir: Directory holding manually placed CAD files.

  Returns:
    Resolved path to the local CAD file, or None if no such file exists.

  Raises:
    id_utils.IdValidationError: If asset_key is not a valid asset id, so it
      cannot name a file outside out_dir.
  """
  id_utils.validate_id(asset_key)
  for path in (out_dir / f"{asset_key}.ply", out_dir / f"{asset_key}.obj"):
    if path.is_file():
      return path.resolve()
  return None


def hash_local_cad(path: Path) -> str:
  """Returns a SHA-256 hex digest identifying a local CAD file's state.

  Covers the file's resolved path, mtime and size, so editing the file
  reloads it.

  Args:
    path: Existing local CAD file path (see find_local_cad).

  Returns:
    The SHA-256 hex digest.
  """
  resolved = path.resolve()
  stat = resolved.stat()
  return hashlib.sha256(
      f"{resolved}\n{stat.st_mtime_ns}\n{stat.st_size}".encode()
  ).hexdigest()


def _export_ply(
    mesh: trimesh.Trimesh,
    dest: Path,
    transform: np.ndarray | None = None,
) -> None:
  """Writes a non-empty mesh to `dest` as binary .ply, applying `transform`."""
  if not len(mesh.vertices) or not len(mesh.faces):
    raise ValueError("The CAD model has no vertices or no faces.")
  if transform is not None:
    mesh.apply_transform(transform)
  mesh.export(str(dest), file_type="ply", encoding="binary")


def _convert_cad(
    cas_stub: cas_service_pb2_grpc.ContentAddressableStorageServiceStub,
    perception_model: perception_model_pb2.PerceptionModel,
    cad_uri: str,
    cad_path_str: str,
    dest: Path,
) -> None:
  """Downloads a CAD file from CAS and exports it to `dest` as binary .ply."""
  raw_cad_bytes = client_helpers.get(cas_stub, cad_uri)
  ext = os.path.splitext(cad_path_str)[1].lower().lstrip(".")
  loaded_mesh = trimesh.load_mesh(io.BytesIO(raw_cad_bytes), file_type=ext)
  _export_ply(loaded_mesh, dest, _extract_target_transform(perception_model))


def write_cas_cad(
    cas_stub: cas_service_pb2_grpc.ContentAddressableStorageServiceStub,
    perception_model: perception_model_pb2.PerceptionModel,
    dest: Path,
) -> None:
  """Downloads a model's CAD file from CAS and writes it to `dest` as .ply.

  The mesh is converted from its original format and moved by the model's
  target_t_mesh, if any.

  Args:
    cas_stub: CAS stub used to download the CAD file.
    perception_model: The pose estimator's PerceptionModel.
    dest: Path to write the binary .ply to.

  Raises:
    ValueError: If the model has no CAD file.
  """
  cad_ref = _find_cad_reference(perception_model)
  if cad_ref is None:
    raise ValueError("The PerceptionModel has no CAD file.")
  cad_uri, cad_path_str = cad_ref
  _convert_cad(cas_stub, perception_model, cad_uri, cad_path_str, dest)


def write_local_cad(src: Path, dest: Path) -> None:
  """Converts a manually placed CAD file and writes it to `dest` as .ply.

  The renderer only reads binary .ply files, so a local .obj or ASCII .ply is
  converted rather than used in place. `src` is left untouched.

  Args:
    src: The local .ply or .obj file (see find_local_cad).
    dest: Path to write the binary .ply to.
  """
  _export_ply(trimesh.load_mesh(src), dest)


def get_local_cad_path_from_asset(  # pylint: disable=dangerous-default-value
    asset_id: id_pb2.Id | None,
    assets_client: installed_assets_client.InstalledAssetsClient | None,
    cas_stub: cas_service_pb2_grpc.ContentAddressableStorageServiceStub | None,
    cad_cache: dict[str, Path] = {},
    output_dir: Path | None = None,
) -> Path | None:
  """Returns a local path to the asset's CAD model, downloading it if needed.

  Args:
    asset_id: Id of the pose estimator data asset holding the CAD model.
    assets_client: Client used to fetch the installed asset.
    cas_stub: CAS stub used to download the CAD file.
    cad_cache: Local CAD paths cached by asset id string.
    output_dir: Directory the converted .ply is written to.

  Returns:
    Path to a local CAD model, or None if none could be found.

  Raises:
    id_utils.IdValidationError: If asset_id is set but malformed.
  """
  if asset_id is None or not asset_id.name:
    return None
  cache_key = id_utils.id_from_proto(asset_id)

  out_dir = output_dir or _DEFAULT_CAD_OUTPUT_DIR
  out_dir.mkdir(parents=True, exist_ok=True)
  if cache_key in cad_cache and cad_cache[cache_key].is_file():
    return cad_cache[cache_key]

  if assets_client is not None and cas_stub is not None:
    try:
      installed_asset = assets_client.get_installed_asset(
          asset_id, view=view_pb2.AssetViewType.ASSET_VIEW_TYPE_FULL
      )
      perception_model = model_asset_utils.unpack_perception_model(
          installed_asset
      )

      cad_ref = _find_cad_reference(perception_model)

      if cad_ref is not None:
        cad_uri, cad_path_str = cad_ref
        logging.info(
            "Downloading CAD model from CAS (%s) for asset '%s'",
            cad_uri,
            cache_key,
        )
        local_cad_path = out_dir / f"{cache_key}.ply"
        staging_path = local_cad_path.with_name(
            f"{local_cad_path.name}.partial"
        )
        try:
          _convert_cad(
              cas_stub, perception_model, cad_uri, cad_path_str, staging_path
          )
          staging_path.rename(local_cad_path)
        except Exception:
          staging_path.unlink(missing_ok=True)
          raise
        cad_cache[cache_key] = local_cad_path
        return local_cad_path
    except Exception as e:  # pylint: disable=broad-except
      logging.debug("Could not load CAD model from asset %s: %s", cache_key, e)

  local_candidates = [
      out_dir / f"{cache_key}.ply",
      out_dir / f"{cache_key}.obj",
  ]
  for cand_path in local_candidates:
    if cand_path.is_file():
      cad_cache[cache_key] = cand_path.resolve()
      return cad_cache[cache_key]

  return None
