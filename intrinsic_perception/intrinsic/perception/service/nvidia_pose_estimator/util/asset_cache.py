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

"""Thread-safe cache of pose estimator assets and their CAD models.

AssetCache keeps, per asset ("package.name"), what the asset specifies
(AssetSpec) and its converted CAD model (CadModel). Each asset owns its CAD
model: a binary .ply file in the cache's directory, and an obj_id under which
users cache the model's mesh and estimators. Neither is ever reused while the
process runs, so a retired CAD model never collides with a newer one.

An asset without a CAD model is never cached. The cache never tears CAD
models down itself: a replaced or removed CAD model moves to a reclaim list
(see AssetCache.pop_reclaimable), and the cache's user tears it down once
nothing uses it.
"""

from __future__ import annotations

from collections.abc import Callable
import dataclasses
import logging
from pathlib import Path
import threading

from intrinsic.assets import id_utils

# Writes a converted CAD model to the given path.
CadWriter = Callable[[Path], None]


@dataclasses.dataclass(frozen=True)
class AssetSpec:
  """What an installed pose estimator asset specifies; compared by value.

  Attributes:
    version: Installed version (a content hash for sideloaded assets).
    prompt: Text prompt from the asset's FoundationPoseEstimatorParams.
    threshold: Confidence threshold from FoundationPoseEstimatorParams.
    cad_hash: Identifies the asset's CAD model, if any; see asset_utils.
    cad_source: The CAD model's CAS reference or local path, for logs.
  """

  version: str | None
  prompt: str | None
  threshold: float | None
  cad_hash: str | None
  cad_source: str | None


@dataclasses.dataclass(frozen=True)
class CadModel:
  """A converted CAD model, owned by one cached asset.

  Attributes:
    obj_id: Identifier under which users cache the model's mesh and estimators.
    path: Path to `<cad_dir>/<asset_key>.<obj_id>.ply`, written by the cache.
  """

  obj_id: int
  path: Path


@dataclasses.dataclass(frozen=True)
class CachedAsset:
  """A cached asset: what it specifies and its CAD model.

  Attributes:
    spec: What the asset specifies.
    cad: The asset's converted CAD model.
  """

  spec: AssetSpec
  cad: CadModel


class AssetCache:
  """Pose estimator assets and their CAD models, keyed by "package.name".

  load() refreshes an asset from a fresh fetch. It keeps the asset's CAD model
  when the asset is re-registered with the same cad_hash, e.g. with only a new
  prompt or confidence threshold. A replaced or removed CAD model is forgotten
  at once and moves to the reclaim list. The cache owns its directory: files
  left there by an earlier process are deleted when the cache is created.

  Locking: load() and remove() of one asset take turns on that asset's load
  lock, held across the fetch, the CAD download and the update, so they apply
  in the order they fetched. Assets do not wait for one another, so a slow
  fetch or download only holds up its own asset. get() and pop_reclaimable()
  only take a short data lock that is never held across I/O, so they never
  wait for a fetch or a download.
  """

  def __init__(self, cad_dir: Path):
    """Initializes the cache.

    Args:
      cad_dir: Directory that converted CAD models are written to. obj_ids
        restart at 1, so .ply and .partial files left there are deleted.
    """
    self._cad_dir = cad_dir
    for leftover in [*cad_dir.glob("*.ply"), *cad_dir.glob("*.partial")]:
      leftover.unlink(missing_ok=True)
    # Guards the fields below; never held across I/O.
    self._lock = threading.Lock()
    self._entries: dict[str, CachedAsset] = {}
    self._reclaimable: list[CadModel] = []
    self._next_obj_id = 1
    # Per asset, the lock that serializes its load() and remove() calls,
    # fetches and downloads included. A thread takes it before _lock, never
    # while holding _lock. A lock is never deleted, as another thread may hold
    # or wait for it.
    self._load_locks: dict[str, threading.Lock] = {}

  def get(self, asset_key: str) -> CachedAsset | None:
    """Returns a cached asset.

    Args:
      asset_key: The asset's "package.name".

    Returns:
      The cached asset, or None if it is not cached.
    """
    with self._lock:
      return self._entries.get(asset_key)

  def load(
      self,
      asset_key: str,
      fetch: Callable[
          [CachedAsset | None], tuple[AssetSpec, CadWriter | None] | None
      ],
  ) -> CachedAsset | None:
    """Refreshes an asset from a fresh fetch, writing its CAD model if needed.

    Calls fetch(current) under the asset's load lock, so a fetch never
    overtakes an earlier load or removal of the same asset. fetch returns None
    to keep the cached entry unchanged (e.g. when the asset cannot be fetched),
    or `(spec, write_cad)` where `write_cad` must be provided whenever
    `spec.cad_hash` is set. fetch must not call into the cache.

    An unchanged spec keeps the cached asset, and an unchanged cad_hash keeps
    its CAD model, unless its file is missing (e.g. deleted from outside), in
    which case it is written again like a new one. A new CAD model is written
    to `<cad_dir>/<asset_key>.<obj_id>.ply` under a new obj_id, and the
    replaced one moves to the reclaim list. A spec without a CAD model removes
    the asset instead, e.g. once it is uninstalled.

    Args:
      asset_key: The asset's "package.name".
      fetch: Fetches the asset, given its cached entry or None.

    Returns:
      The cached asset, or None if it has no CAD model.

    Raises:
      id_utils.IdValidationError: If asset_key is not a valid asset id, so it
        cannot name a file outside the cache's directory.
      RuntimeError: If fetch returns a cad_hash without a CAD writer.
    """
    id_utils.validate_id(asset_key)
    with self._load_lock(asset_key):
      current = self.get(asset_key)
      fetched = fetch(current)
      if fetched is None:
        return current
      spec, write_cad = fetched
      if spec.cad_hash is None:
        cad = None
      else:
        if write_cad is None:
          raise RuntimeError(f"No CAD writer for the CAD model of {asset_key}.")
        same_cad = (
            current is not None and spec.cad_hash == current.spec.cad_hash
        )
        if same_cad and current.cad.path.is_file():
          if spec == current.spec:
            return current
          cad = current.cad
        else:
          if same_cad:
            logging.warning(
                "The CAD model file %s of asset '%s' is missing; writing it"
                " again.",
                current.cad.path,
                asset_key,
            )
          cad = self._write_cad(asset_key, write_cad)
      loaded = CachedAsset(spec=spec, cad=cad) if cad is not None else None
      if loaded is not None:
        logging.info(
            "Loaded asset '%s' (version %s): text_prompt '%s', confidence"
            " threshold %s, CAD model %s.",
            asset_key,
            spec.version,
            spec.prompt,
            spec.threshold,
            spec.cad_source,
        )
      with self._lock:
        if loaded is None:
          self._entries.pop(asset_key, None)
        else:
          self._entries[asset_key] = loaded
        if current is not None and current.cad is not cad:
          self._reclaimable.append(current.cad)
      return loaded

  def remove(self, asset_key: str) -> None:
    """Forgets an asset and moves its CAD model to the reclaim list.

    Waits for a load of the asset in progress, so an earlier fetch never
    brings the asset back.

    Args:
      asset_key: The asset's "package.name"; ignored if it is not cached.
    """
    with self._load_lock(asset_key), self._lock:
      removed = self._entries.pop(asset_key, None)
      if removed is not None:
        self._reclaimable.append(removed.cad)

  def pop_reclaimable(self) -> list[CadModel]:
    """Returns the CAD models retired since the last call, and forgets them.

    The caller takes them over: once nothing uses them, it evicts their meshes
    and estimators and deletes their files.

    Returns:
      The retired CAD models, oldest first.
    """
    with self._lock:
      reclaimable, self._reclaimable = self._reclaimable, []
    return reclaimable

  def _load_lock(self, asset_key: str) -> threading.Lock:
    """Returns the load lock for `asset_key`, creating it on first use."""
    with self._lock:
      return self._load_locks.setdefault(asset_key, threading.Lock())

  def _write_cad(self, asset_key: str, write_cad: CadWriter) -> CadModel:
    """Writes a CAD model under a new obj_id via a temporary staging file."""
    with self._lock:
      obj_id = self._next_obj_id
      self._next_obj_id += 1
    path = self._cad_dir / f"{asset_key}.{obj_id}.ply"
    staging_path = path.with_name(f"{path.name}.partial")
    self._cad_dir.mkdir(parents=True, exist_ok=True)
    try:
      write_cad(staging_path)
      staging_path.rename(path)
    finally:
      staging_path.unlink(missing_ok=True)  # Only left behind on failure.
    return CadModel(obj_id=obj_id, path=path)
