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

"""KeyValueStore loading and materialization for CaptureResult."""

from __future__ import annotations

from collections.abc import Callable
from collections.abc import Mapping
from collections.abc import Sequence
from concurrent import futures
import queue
import threading
import time
from typing import TypeVar

from intrinsic.math.python import pose3
from intrinsic.math.python import proto_conversion as math_proto_conversion
from intrinsic.perception.client.v1.python import _kvstore_utils
from intrinsic.perception.client.v1.python import image_utils
from intrinsic.perception.client.v1.python.camera import data_classes
from intrinsic.perception.proto.v1 import capture_data_pb2
from intrinsic.perception.proto.v1 import capture_result_pb2
from intrinsic.perception.proto.v1 import image_buffer_pb2
from intrinsic.perception.proto.v1 import sensor_image_pb2
from intrinsic.platform.pubsub import storage_location_pb2

PubSubLike = _kvstore_utils.PubSubLike
DEFAULT_KVSTORE_READ_TIMEOUT_SEC: float = (
    _kvstore_utils.DEFAULT_KVSTORE_READ_TIMEOUT_SEC
)

_MAX_FETCH_WORKERS = 16
_ItemT = TypeVar("_ItemT")
_KeyT = TypeVar("_KeyT")
_ValT = TypeVar("_ValT")

_fetch_executor_lock = threading.Lock()
_fetch_executor: futures.ThreadPoolExecutor | None = None


def _get_fetch_executor() -> futures.ThreadPoolExecutor:
  """Returns the lazily initialized shared leaf executor for KVStore reads.

  Callers must only submit leaf I/O tasks (never tasks that wait on other
  submissions to the same pool) to avoid thread-pool starvation deadlocks.
  """
  global _fetch_executor
  executor = _fetch_executor
  if executor is not None:
    return executor
  with _fetch_executor_lock:
    if _fetch_executor is None:
      _fetch_executor = futures.ThreadPoolExecutor(
          max_workers=_MAX_FETCH_WORKERS,
          thread_name_prefix="kvstore_fetch",
      )
    return _fetch_executor


def _run_leaf_tasks_concurrently(
    items: Sequence[_ItemT],
    fn: Callable[[_ItemT], tuple[_KeyT, _ValT]],
    *,
    deadline: float | None = None,
    executor: futures.Executor | None = None,
    context: str = "completing concurrent KVStore reads",
) -> dict[_KeyT, _ValT]:
  """Runs leaf I/O tasks concurrently (or inline for <= 1 / timeout=0)."""
  if not items:
    return {}
  if len(items) == 1 or deadline is None:
    return dict(fn(item) for item in items)
  _remaining_timeout_or_raise(deadline, context=context)
  pool = _get_fetch_executor() if executor is None else executor
  submitted: list[futures.Future[tuple[_KeyT, _ValT]]] = []
  try:
    for item in items:
      submitted.append(pool.submit(fn, item))
    wait_timeout = _remaining_timeout_or_raise(deadline, context=context)
    return dict(
        future.result()
        for future in futures.as_completed(submitted, timeout=wait_timeout)
    )
  except BaseException:
    for future in submitted:
      future.cancel()
    raise


def _deadline_from_timeout(timeout: float) -> float | None:
  """Returns a monotonic deadline for `timeout > 0`, or `None` for `0`."""
  _kvstore_utils.validate_timeout(timeout)
  return time.monotonic() + timeout if timeout > 0 else None


def _remaining_timeout_or_raise(
    deadline: float | None,
    *,
    context: str,
) -> float:
  """Returns remaining timeout seconds, raising `TimeoutError` if expired."""
  if deadline is None:
    return 0.0
  remaining = deadline - time.monotonic()
  if remaining <= 0.0:
    raise TimeoutError(f"Timed out before {context}.")
  return remaining


def _validate_storage_location(
    location: storage_location_pb2.StorageLocation,
    *,
    key_field_name: str = "storage_location.key",
) -> None:
  """Validates that `location` is non-None with literal key and valid store."""
  if location is None:
    raise ValueError("CaptureResult storage_location cannot be None.")
  _kvstore_utils.validate_literal_key(location.key, field_name=key_field_name)
  _kvstore_utils.validate_store(location.store)


def _validate_capture_result_proto(
    capture_result_proto: capture_result_pb2.CaptureResult,
) -> None:
  """Validates that `capture_result_proto` has non-empty sensor buffers."""
  if capture_result_proto is None:
    raise ValueError("Capture result cannot be None.")
  if not capture_result_proto.sensor_images:
    raise ValueError("Capture result does not contain any sensor images.")
  for sensor_image in capture_result_proto.sensor_images:
    if not sensor_image.HasField("buffer"):
      raise ValueError("Sensor image buffer cannot be None.")


def _external_buffers(
    sensor_images: Sequence[sensor_image_pb2.SensorImage],
) -> list[tuple[int, image_buffer_pb2.ImageBuffer]]:
  """Returns `(idx, ImageBuffer)` pairs with `buffer_storage_location`."""
  return [
      (idx, si.buffer)
      for idx, si in enumerate(sensor_images)
      if si.HasField("buffer") and si.buffer.HasField("buffer_storage_location")
  ]


def _validate_external_buffers(
    external: Sequence[tuple[int, image_buffer_pb2.ImageBuffer]],
) -> None:
  """Validates `buffer_storage_location` for each external image buffer."""
  for _, buf in external:
    _validate_storage_location(
        buf.buffer_storage_location,
        key_field_name="buffer_storage_location.key",
    )


def _fetch_one_external_buffer(
    buf: image_buffer_pb2.ImageBuffer,
    *,
    pub_sub: PubSubLike | None,
    deadline: float | None,
) -> _kvstore_utils.ByteBuffer:
  """Fetches a raw KVStore buffer for one validated external `ImageBuffer`."""
  loc = buf.buffer_storage_location
  remaining = _remaining_timeout_or_raise(
      deadline,
      context=(
          "fetching external image buffer"
          f" (store={loc.store!r}, key={loc.key!r})"
      ),
  )
  return image_utils.resolve_image_buffer_view(
      image=buf, pub_sub=pub_sub, timeout=remaining
  )


def _fetch_external_buffers(
    external: Sequence[tuple[int, image_buffer_pb2.ImageBuffer]],
    *,
    pub_sub: PubSubLike | None,
    deadline: float | None,
    executor: futures.Executor | None,
) -> dict[int, _kvstore_utils.ByteBuffer]:
  """Validates and fetches raw payloads for `(idx, ImageBuffer)` pairs."""
  if not external:
    return {}
  _validate_external_buffers(external)

  def _fetch_one(
      item: tuple[int, image_buffer_pb2.ImageBuffer],
  ) -> tuple[int, _kvstore_utils.ByteBuffer]:
    sensor_idx, buf = item
    return (
        sensor_idx,
        _fetch_one_external_buffer(buf, pub_sub=pub_sub, deadline=deadline),
    )

  return _run_leaf_tasks_concurrently(
      external,
      _fetch_one,
      deadline=deadline,
      executor=executor,
      context="fetching external image buffers",
  )


def _read_capture_result_metadata(
    location: storage_location_pb2.StorageLocation,
    *,
    pub_sub: PubSubLike | None,
    deadline: float | None,
) -> capture_result_pb2.CaptureResult:
  """Reads and unpacks a `CaptureResult` metadata proto from `KeyValueStore`."""
  _validate_storage_location(location)
  context = (
      f"reading CaptureResult metadata (store={location.store!r},"
      f" key={location.key!r})"
  )
  _remaining_timeout_or_raise(deadline, context=context)
  kv_store = _kvstore_utils.open_kvstore(pub_sub, location.store)
  remaining = _remaining_timeout_or_raise(deadline, context=context)
  any_msg = _kvstore_utils.kvstore_get_any(
      kv_store, location.key, timeout=remaining
  )
  capture_result = capture_result_pb2.CaptureResult()
  if not any_msg.Unpack(capture_result):
    raise ValueError(
        "Failed to unpack CaptureResult proto from KV store"
        f" '{location.store}' at key '{location.key}'."
    )
  return capture_result


def _build_capture_result(
    capture_result_proto: capture_result_pb2.CaptureResult,
    resolved_by_index: Mapping[int, _kvstore_utils.ByteBuffer],
    *,
    sensor_names: Mapping[int, str] | None = None,
    world_t_camera: pose3.Pose3 | None = None,
) -> data_classes.CaptureResult:
  """Builds a `data_classes.CaptureResult` from resolved sensor buffers."""
  resolved_bytes_by_index = (
      [
          resolved_by_index.get(idx)
          for idx in range(len(capture_result_proto.sensor_images))
      ]
      if resolved_by_index
      else None
  )
  return data_classes.CaptureResult(
      capture_result_proto,
      sensor_names=sensor_names,
      world_t_camera=world_t_camera,
      resolved_bytes_by_index=resolved_bytes_by_index,
  )


def _load_capture_result_with_deadline(
    location: storage_location_pb2.StorageLocation,
    *,
    pub_sub: PubSubLike | None,
    sensor_names: Mapping[int, str] | None,
    world_t_camera: pose3.Pose3 | None,
    deadline: float | None,
    executor: futures.Executor | None,
) -> data_classes.CaptureResult:
  """Loads one `CaptureResult` and its external buffers under `deadline`."""
  capture_result_proto = _read_capture_result_metadata(
      location, pub_sub=pub_sub, deadline=deadline
  )
  _validate_capture_result_proto(capture_result_proto)
  resolved_by_index = _fetch_external_buffers(
      _external_buffers(capture_result_proto.sensor_images),
      pub_sub=pub_sub,
      deadline=deadline,
      executor=executor,
  )
  return _build_capture_result(
      capture_result_proto,
      resolved_by_index,
      sensor_names=sensor_names,
      world_t_camera=world_t_camera,
  )


def materialize_capture_result_buffers(
    capture_result_proto: capture_result_pb2.CaptureResult,
    *,
    pub_sub: PubSubLike | None = None,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    executor: futures.Executor | None = None,
) -> capture_result_pb2.CaptureResult:
  """Resolves any `buffer_storage_location` fields into inline `buffer.data`.

  Fetches all external sensor buffers before mutating `capture_result_proto`, so
  an error on any sensor leaves the proto unchanged.

  Args:
    capture_result_proto: `CaptureResult` proto to materialize in place.
    pub_sub: Optional `PubSub` instance (lazy default `PubSub()` when `None`).
    timeout: Total read timeout budget in seconds.
    executor: Optional executor for concurrent external buffer reads (uses the
      shared lazy executor when `None`).

  Returns:
    The mutated `capture_result_proto`.

  Raises:
    ValueError: If `capture_result_proto`, `timeout`, or any external storage
      location is invalid.
    TimeoutError: If a positive `timeout` expires before reads complete.
  """
  if capture_result_proto is None:
    raise ValueError("Capture result cannot be None.")
  deadline = _deadline_from_timeout(timeout)
  sensor_images = list(capture_result_proto.sensor_images)
  resolved_by_index = _fetch_external_buffers(
      _external_buffers(sensor_images),
      pub_sub=pub_sub,
      deadline=deadline,
      executor=executor,
  )
  saved_locations: dict[int, storage_location_pb2.StorageLocation] = {}
  try:
    for idx in list(resolved_by_index):
      loc = storage_location_pb2.StorageLocation()
      loc.CopyFrom(sensor_images[idx].buffer.buffer_storage_location)
      saved_locations[idx] = loc
      sensor_images[idx].buffer.data = bytes(resolved_by_index.pop(idx))
  except BaseException:
    for idx, loc in saved_locations.items():
      if not sensor_images[idx].buffer.HasField("buffer_storage_location"):
        sensor_images[idx].buffer.buffer_storage_location.CopyFrom(loc)
    raise
  return capture_result_proto


def _world_t_camera_from_capture_data(
    capture_data: capture_data_pb2.CaptureData,
) -> pose3.Pose3 | None:
  """Converts `capture_data.world_t_camera` to `Pose3`, or `None` if unset."""
  return (
      math_proto_conversion.pose_from_proto(capture_data.world_t_camera)
      if capture_data.HasField("world_t_camera")
      else None
  )


def _fetch_captures_pipelined(
    entries: Sequence[capture_data_pb2.CaptureData],
    *,
    pub_sub: PubSubLike | None,
    deadline: float,
    executor: futures.Executor | None,
) -> tuple[
    list[capture_result_pb2.CaptureResult],
    list[dict[int, _kvstore_utils.ByteBuffer]],
]:
  """Pipelines metadata and external buffer reads on the caller thread."""
  _remaining_timeout_or_raise(
      deadline, context="reading CaptureResult metadata"
  )
  pool = _get_fetch_executor() if executor is None else executor
  protos: dict[int, capture_result_pb2.CaptureResult] = {}
  resolved: list[dict[int, _kvstore_utils.ByteBuffer]] = [{} for _ in entries]
  done_queue: queue.SimpleQueue[
      tuple[int, None, futures.Future[capture_result_pb2.CaptureResult]]
      | tuple[int, int, futures.Future[_kvstore_utils.ByteBuffer]]
  ] = queue.SimpleQueue()
  submitted: list[
      futures.Future[capture_result_pb2.CaptureResult]
      | futures.Future[_kvstore_utils.ByteBuffer]
  ] = []
  in_flight = 0
  try:
    for cap_idx, entry in enumerate(entries):
      fut = pool.submit(
          _read_capture_result_metadata,
          entry.capture_result_location,
          pub_sub=pub_sub,
          deadline=deadline,
      )
      submitted.append(fut)
      in_flight += 1
      fut.add_done_callback(
          lambda f, idx=cap_idx: done_queue.put((idx, None, f))
      )

    while in_flight:
      try:
        event = done_queue.get_nowait()
      except queue.Empty:
        wait_timeout = _remaining_timeout_or_raise(
            deadline, context="loading CaptureResults"
        )
        try:
          event = done_queue.get(timeout=wait_timeout)
        except queue.Empty as exc:
          raise TimeoutError("Timed out while loading CaptureResults.") from exc
      in_flight -= 1
      if event[1] is not None:
        cap_idx, sensor_idx, buf_fut = event
        resolved[cap_idx][sensor_idx] = buf_fut.result()
        continue
      cap_idx, _, meta_fut = event
      proto = meta_fut.result()
      _validate_capture_result_proto(proto)
      external = _external_buffers(proto.sensor_images)
      _validate_external_buffers(external)
      protos[cap_idx] = proto
      if external:
        _remaining_timeout_or_raise(
            deadline, context="fetching external image buffers"
        )
        for sensor_idx, buf in external:
          buf_fut = pool.submit(
              _fetch_one_external_buffer,
              buf,
              pub_sub=pub_sub,
              deadline=deadline,
          )
          submitted.append(buf_fut)
          in_flight += 1
          buf_fut.add_done_callback(
              lambda f, c=cap_idx, s=sensor_idx: done_queue.put((c, s, f))
          )
  except BaseException:
    for fut in submitted:
      fut.cancel()
    raise

  return [protos[i] for i in range(len(entries))], resolved


def load_capture_result_from_capture_data(
    capture_data: capture_data_pb2.CaptureData,
    *,
    pub_sub: PubSubLike | None = None,
    sensor_names: Mapping[int, str] | None = None,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    executor: futures.Executor | None = None,
) -> data_classes.CaptureResult:
  """Loads a `CaptureResult` and optional `world_t_camera` from `CaptureData`.

  Args:
    capture_data: `CaptureData` referencing the KVStore location and optional
      `world_t_camera` pose.
    pub_sub: Optional `PubSub` instance (lazy default `PubSub()` when `None`).
    sensor_names: Optional mapping from `sensor_id` to display name (falls back
      to `str(sensor_id)` when `None`).
    timeout: Total read timeout budget in seconds.
    executor: Optional executor for concurrent external buffer reads (uses the
      shared lazy executor when `None`).

  Returns:
    The loaded `data_classes.CaptureResult` wrapper.

  Raises:
    ValueError: If `capture_data`, `capture_data.capture_result_location`,
      `world_t_camera`, `timeout`, or the stored proto is invalid.
    TimeoutError: If a positive `timeout` expires before metadata or external
      reads complete.
  """
  if capture_data is None:
    raise ValueError("CaptureData cannot be None.")
  if not capture_data.HasField("capture_result_location"):
    raise ValueError("CaptureData is missing capture_result_location.")
  return load_capture_result(
      capture_data.capture_result_location,
      pub_sub=pub_sub,
      sensor_names=sensor_names,
      world_t_camera=_world_t_camera_from_capture_data(capture_data),
      timeout=timeout,
      executor=executor,
  )


def load_capture_results(
    capture_data: Sequence[capture_data_pb2.CaptureData],
    *,
    pub_sub: PubSubLike | None = None,
    sensor_names: Mapping[int, str] | None = None,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    executor: futures.Executor | None = None,
) -> list[data_classes.CaptureResult]:
  """Loads `CaptureResult` objects for a sequence of `CaptureData` protos.

  Validates all entries upfront, then pipelines metadata and external buffer
  reads on the caller thread under a shared `timeout` deadline (running inline
  for `len(capture_data) == 1` or `timeout == 0.0`), preserving input order.

  Args:
    capture_data: Sequence of `CaptureData` protos.
    pub_sub: Optional `PubSub` instance (lazy default `PubSub()` when `None`).
    sensor_names: Optional mapping from `sensor_id` to display name (falls back
      to `str(sensor_id)` when `None`).
    timeout: Total read timeout budget in seconds across the batch.
    executor: Optional executor for concurrent KVStore reads (uses the shared
      lazy executor when `None`).

  Returns:
    A list of `data_classes.CaptureResult` wrappers in the same order as
    `capture_data`.

  Raises:
    ValueError: If `capture_data`, `timeout`, any entry/location/pose, or any
      loaded proto is invalid.
    TimeoutError: If a positive `timeout` expires before reads complete.
  """
  if capture_data is None:
    raise ValueError("CaptureData sequence cannot be None.")
  deadline = _deadline_from_timeout(timeout)
  entries = list(capture_data)
  world_t_cameras: list[pose3.Pose3 | None] = []
  for entry in entries:
    if entry is None:
      raise ValueError("CaptureData entry cannot be None.")
    if not entry.HasField("capture_result_location"):
      raise ValueError("CaptureData is missing capture_result_location.")
    _validate_storage_location(entry.capture_result_location)
    world_t_cameras.append(_world_t_camera_from_capture_data(entry))

  if not entries:
    return []
  if len(entries) == 1 or deadline is None:
    return [
        _load_capture_result_with_deadline(
            entry.capture_result_location,
            pub_sub=pub_sub,
            sensor_names=sensor_names,
            world_t_camera=world_t_camera,
            deadline=deadline,
            executor=executor,
        )
        for entry, world_t_camera in zip(entries, world_t_cameras, strict=True)
    ]

  protos, resolved = _fetch_captures_pipelined(
      entries, pub_sub=pub_sub, deadline=deadline, executor=executor
  )
  return [
      _build_capture_result(
          proto,
          resolved_by_index,
          sensor_names=sensor_names,
          world_t_camera=world_t_camera,
      )
      for proto, resolved_by_index, world_t_camera in zip(
          protos, resolved, world_t_cameras, strict=True
      )
  ]


def load_capture_result(
    location: storage_location_pb2.StorageLocation,
    *,
    pub_sub: PubSubLike | None = None,
    sensor_names: Mapping[int, str] | None = None,
    world_t_camera: pose3.Pose3 | None = None,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    executor: futures.Executor | None = None,
) -> data_classes.CaptureResult:
  """Loads a `CaptureResult` and its external raw buffers from `KeyValueStore`.

  Raw sensor buffers are decoded zero-copy from PEP 3118 buffers returned by
  `KeyValueStore.get_raw_buffer` without copying multi-megabyte payloads into
  `bytes` or `ImageBuffer.data`.
  Call `result.to_materialized_proto()` when a self-contained inline protobuf is
  needed for offline serialization or debug logging.

  Args:
    location: KVStore `(store, key)` of the `CaptureResult`.
    pub_sub: Optional `PubSub` instance (lazy default `PubSub()` when `None`).
    sensor_names: Optional mapping from `sensor_id` to display name (falls back
      to `str(sensor_id)` when `None`).
    world_t_camera: Optional camera pose in the world frame (leaves pose unset
      when `None`).
    timeout: Total read timeout budget in seconds.
    executor: Optional executor for concurrent external buffer reads (uses the
      shared lazy executor when `None`).

  Returns:
    The loaded `data_classes.CaptureResult` wrapper.

  Raises:
    ValueError: If `location`, `timeout`, or the stored proto is invalid.
    TimeoutError: If a positive `timeout` expires before metadata or external
      reads complete.
  """
  return _load_capture_result_with_deadline(
      location,
      pub_sub=pub_sub,
      sensor_names=sensor_names,
      world_t_camera=world_t_camera,
      deadline=_deadline_from_timeout(timeout),
      executor=executor,
  )
