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

"""Private KeyValueStore transport and transient-retry helpers."""

from __future__ import annotations

from collections.abc import Callable
import logging
import math
import threading
import time
from typing import Protocol
from typing import TYPE_CHECKING
from typing import TypeAlias
from typing import TypeVar

from google.protobuf import any_pb2

# LINT.IfChange(default_kvstore_timeout)
DEFAULT_KVSTORE_READ_TIMEOUT_SEC = 5.0
# LINT.ThenChange(//intrinsic_perception/intrinsic/perception/storage/kvstore_options.h:default_kvstore_timeout)

# Bounded retry window for transient Zenoh routing races on freshly opened
# sessions (b/577138515), matching C++ `kvstore_utils.cc`.
# LINT.IfChange(kvstore_not_found_retry)
_KVSTORE_NOT_FOUND_RETRY_WINDOW_SEC = 2.0
_KVSTORE_NOT_FOUND_RETRY_DELAY_MIN_SEC = 0.01
_KVSTORE_NOT_FOUND_RETRY_DELAY_MAX_SEC = 0.25
_KVSTORE_NOT_FOUND_RETRY_DELAY_FACTOR = 2.0
# LINT.ThenChange(//intrinsic_perception/intrinsic/perception/storage/kvstore_utils.cc:kvstore_not_found_retry)
_RESERVED_STORE_ROOTS = frozenset({"in", "@"})

_T = TypeVar("_T")
_default_pubsub_lock = threading.Lock()
_default_pubsub_instance: PubSubLike | None = None


if TYPE_CHECKING:
  import _typeshed  # pylint: disable=g-import-not-at-top

  ByteBuffer: TypeAlias = _typeshed.ReadableBuffer
else:
  ByteBuffer: TypeAlias = bytes | memoryview


class KeyValueStoreLike(Protocol):
  """Structural protocol for `pubsub.KeyValueStore` and test fakes."""

  def get(self, key: str, timeout: int = 10) -> any_pb2.Any:
    """Reads a packed `google.protobuf.Any` entry at `key`.

    Args:
      key: Literal key inside the store namespace.
      timeout: Non-negative integer query timeout in seconds.

    Returns:
      The stored `google.protobuf.Any` message.
    """
    ...

  def get_raw(
      self, key: str, timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC
  ) -> bytes:
    """Reads raw binary bytes stored at `key`.

    Args:
      key: Literal key inside the store namespace.
      timeout: Finite, non-negative query timeout in seconds.

    Returns:
      The stored raw byte payload.
    """
    ...

  def get_raw_buffer(self, key: str, timeout: float) -> ByteBuffer:
    """Reads a read-only PEP 3118 raw byte buffer stored at `key`.

    Args:
      key: Literal key inside the store namespace.
      timeout: Finite, non-negative query timeout in seconds.

    Returns:
      The stored raw byte payload as a read-only PEP 3118 buffer.
    """
    ...


class PubSubLike(Protocol):
  """Structural protocol for `pubsub.PubSub` and test fakes."""

  def key_value_store(
      self, prefix_override: str | None = None
  ) -> KeyValueStoreLike:
    """Returns a `KeyValueStoreLike` for `prefix_override`.

    Args:
      prefix_override: Explicit store prefix, or `None` for the default store.

    Returns:
      A `KeyValueStoreLike` bound to the requested store namespace.
    """
    ...


def _get_default_pubsub() -> PubSubLike:
  """Lazily initializes a default `PubSub` instance for KVStore reads."""
  global _default_pubsub_instance
  instance = _default_pubsub_instance
  if instance is not None:
    return instance
  with _default_pubsub_lock:
    if _default_pubsub_instance is None:
      # Lazy import keeps perception client libraries importable in pure-Python
      # SDK wheels where the compiled `pubsub` extension is not bundled.
      from intrinsic.platform.pubsub.python import pubsub  # pylint: disable=g-import-not-at-top

      _default_pubsub_instance = pubsub.PubSub()
    return _default_pubsub_instance


def validate_literal_key(value: str, *, field_name: str = "key") -> None:
  """Validates that `value` is a non-empty literal Zenoh key/store path.

  Rejects leading/trailing slashes, empty segments (`//`), Zenoh wildcard or
  query selector characters (`*`, `?`, `#`), and ASCII control characters so
  untrusted `StorageLocation` inputs cannot perform wildcard queries, C-string
  truncation, or log injection.

  Args:
    value: Key or store name to validate.
    field_name: Name of the field included in error messages.

  Raises:
    ValueError: If `value` is empty or contains invalid path, selector, or
      control characters.
  """
  if not value:
    raise ValueError(f"KVStore {field_name} must not be empty.")
  if value.startswith("/") or value.endswith("/") or "//" in value:
    raise ValueError(
        f"KVStore {field_name} must not have leading, trailing, or empty '/'"
        f" segments: {value!r}."
    )
  if any(ch in value for ch in ("*", "?", "#")):
    raise ValueError(
        f"KVStore {field_name} must not contain Zenoh wildcard or selector"
        f" characters ('*', '?', '#'): {value!r}."
    )
  if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in value):
    raise ValueError(
        f"KVStore {field_name} must not contain control characters: {value!r}."
    )


def validate_timeout(timeout: float) -> None:
  """Validates that `timeout` is a finite, non-negative real number.

  Args:
    timeout: Timeout duration in seconds to validate.

  Raises:
    ValueError: If `timeout` is a `bool`, non-numeric, non-finite, or negative.
  """
  if (
      isinstance(timeout, bool)
      or not isinstance(timeout, (int, float))
      or not math.isfinite(timeout)
      or timeout < 0
  ):
    raise ValueError(
        f"Timeout must be finite and non-negative, got {timeout!r}."
    )


def validate_store(store: str) -> None:
  """Validates `store` as empty (default store) or a non-reserved literal key.

  Args:
    store: KVStore prefix name (`""` selects the default store).

  Raises:
    ValueError: If `store` is non-empty and violates literal-key syntax or
      targets a reserved Zenoh namespace (`"in"` or `"@"`).
  """
  if not store:
    return
  validate_literal_key(store, field_name="store")
  if store.split("/", 1)[0] in _RESERVED_STORE_ROOTS:
    raise ValueError(
        "KVStore store must not target reserved Zenoh namespace"
        f" ('in' or '@'): {store!r}."
    )


def open_kvstore(pub_sub: PubSubLike | None, store: str) -> KeyValueStoreLike:
  """Opens the KVStore for `store` (mapping `""` to the default store).

  Args:
    pub_sub: Optional `PubSub` instance. When `None`, a process-wide default
      `pubsub.PubSub()` is lazily initialized.
    store: Store prefix name, or `""` for the default store.

  Returns:
    A `KeyValueStoreLike` handle for the requested store.

  Raises:
    ValueError: If a non-empty `store` fails literal-key validation or targets a
      reserved Zenoh namespace (`in` or `@`).
  """
  validate_store(store)
  ps = _get_default_pubsub() if pub_sub is None else pub_sub
  return ps.key_value_store(store or None)


def _is_transient_not_found(exc: Exception) -> bool:
  """Returns True if `exc` represents an Abseil/pybind11 NOT_FOUND status."""
  status_obj = getattr(exc, "status", None)
  if status_obj is not None and callable(getattr(status_obj, "code", None)):
    return "NOT_FOUND" in str(status_obj.code())
  if isinstance(exc, RuntimeError):
    msg = str(exc)
    return msg.startswith("NOT_FOUND:") or "[NOT_FOUND]" in msg
  return False


def read_with_transient_not_found_retry(
    fetch_fn: Callable[[float], _T],
    description: str,
    key: str,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
) -> _T:
  """Executes `fetch_fn(remaining_timeout)` with bounded NOT_FOUND retries.

  Args:
    fetch_fn: Callable invoked with the remaining timeout budget in seconds.
    description: Human-readable resource label used in retry warning logs.
    key: Key being read, included in retry warning logs.
    timeout: Finite, non-negative total timeout budget in seconds.

  Returns:
    The value returned by `fetch_fn` upon success.

  Raises:
    ValueError: If `timeout` is not a finite, non-negative real number.
    Exception: Re-raises the last exception from `fetch_fn` immediately for
      non-`NOT_FOUND` errors or once the retry window / deadline is exhausted.
  """
  validate_timeout(timeout)
  now = time.monotonic()
  deadline = now + timeout
  retry_deadline = min(deadline, now + _KVSTORE_NOT_FOUND_RETRY_WINDOW_SEC)
  delay = _KVSTORE_NOT_FOUND_RETRY_DELAY_MIN_SEC
  while True:
    remaining = max(0.0, deadline - time.monotonic())
    try:
      return fetch_fn(remaining)
    except Exception as exc:  # pylint: disable=broad-exception-caught
      now_after_error = time.monotonic()
      if (
          not _is_transient_not_found(exc)
          or now_after_error + delay > retry_deadline
          or now_after_error + delay >= deadline
      ):
        raise
      logging.warning(
          "%s '%s' not found yet, retrying in %.3fs.", description, key, delay
      )
      time.sleep(delay)
      if time.monotonic() >= deadline:
        raise
      delay = min(
          delay * _KVSTORE_NOT_FOUND_RETRY_DELAY_FACTOR,
          _KVSTORE_NOT_FOUND_RETRY_DELAY_MAX_SEC,
      )


def kvstore_get_any(
    kv_store: KeyValueStoreLike,
    key: str,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    *,
    description: str = "capture result",
) -> any_pb2.Any:
  """Reads a packed `google.protobuf.Any` with transient NOT_FOUND retry.

  Args:
    kv_store: Store handle to query.
    key: Literal KVStore key to read.
    timeout: Finite, non-negative total timeout budget in seconds.
    description: Human-readable resource label used in retry warning logs.

  Returns:
    The stored `google.protobuf.Any` message.

  Raises:
    ValueError: If `key` or `timeout` fails validation.
    Exception: Propagates underlying store errors once retries stop.
  """
  validate_literal_key(key, field_name="key")
  return read_with_transient_not_found_retry(
      lambda remaining: kv_store.get(key, max(0, math.ceil(remaining))),
      description=description,
      key=key,
      timeout=timeout,
  )


def kvstore_get_raw(
    kv_store: KeyValueStoreLike,
    key: str,
    timeout: float = DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    *,
    description: str = "image buffer",
) -> bytes:
  """Reads raw `bytes` from `kv_store` with transient NOT_FOUND retry.

  Args:
    kv_store: Store handle to query.
    key: Literal KVStore key to read.
    timeout: Finite, non-negative total timeout budget in seconds.
    description: Human-readable resource label used in retry warning logs.

  Returns:
    The stored raw byte payload.

  Raises:
    ValueError: If `key` or `timeout` fails validation.
    Exception: Propagates underlying store errors once retries stop.
  """
  validate_literal_key(key, field_name="key")
  return read_with_transient_not_found_retry(
      lambda remaining: bytes(kv_store.get_raw(key, remaining)),
      description=description,
      key=key,
      timeout=timeout,
  )


def kvstore_get_raw_buffer(
    kv_store: KeyValueStoreLike,
    key: str,
    timeout: float,
    *,
    description: str,
) -> ByteBuffer:
  """Reads a raw byte buffer from `kv_store` with transient NOT_FOUND retry.

  Calls `kv_store.get_raw_buffer(key=key, timeout=...)` so callers can consume
  zero-copy PEP 3118 buffers (such as `pubsub.RawBuffer` or a read-only
  `memoryview`).

  Args:
    kv_store: Store handle to query.
    key: Literal KVStore key to read.
    timeout: Finite, non-negative total timeout budget in seconds.
    description: Human-readable resource label used in retry warning logs.

  Returns:
    The stored raw byte payload as a read-only PEP 3118 buffer.

  Raises:
    ValueError: If `key` or `timeout` fails validation.
    Exception: Propagates underlying store errors once retries stop.
  """
  validate_literal_key(value=key, field_name="key")
  return read_with_transient_not_found_retry(
      fetch_fn=lambda remaining: kv_store.get_raw_buffer(
          key=key, timeout=remaining
      ),
      description=description,
      key=key,
      timeout=timeout,
  )
