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

"""Keyed reader-writer lock with automatic cleanup of idle keys."""

from collections.abc import Hashable
from collections.abc import Iterator
import contextlib
import dataclasses
import threading
from typing import Generic
from typing import TypeVar

_K = TypeVar("_K", bound=Hashable)


@dataclasses.dataclass
class _LockState:
  """Tracks active and waiting readers/writers for a single key."""

  cond: threading.Condition
  readers: int = 0
  writer: bool = False
  waiting_writers: int = 0
  refs: int = 0


class KeyedReadWriteLock(Generic[_K]):
  """Per-key writer-preferring reader-writer lock that evicts idle keys.

  Multiple callers may hold `read(key)` concurrently for the same key, while
  `write(key)` waits for in-flight readers/writers on `key` and blocks new
  callers on `key` (preventing writer starvation under continuous reads).
  Operations on distinct keys never block one another. Once the last active or
  waiting caller for `key` exits, its internal lock state is removed
  automatically.
  """

  def __init__(self) -> None:
    self._lock = threading.Lock()
    self._states: dict[_K, _LockState] = {}

  def __len__(self) -> int:
    """Returns the number of keys currently tracked (active or waiting)."""
    with self._lock:
      return len(self._states)

  def _get_state(self, key: _K) -> _LockState:
    """Returns lock state for `key` with incremented refcount (under _lock)."""
    state = self._states.get(key)
    if state is None:
      state = _LockState(cond=threading.Condition(self._lock))
      self._states[key] = state
    state.refs += 1
    return state

  def _put_state(self, key: _K, state: _LockState) -> None:
    """Decrements refcount and removes unused lock state (under _lock)."""
    state.refs -= 1
    if state.refs == 0:
      self._states.pop(key, None)

  @contextlib.contextmanager
  def read(self, key: _K) -> Iterator[None]:
    """Acquires a shared read lock for `key`."""
    with self._lock:
      state = self._get_state(key)
      try:
        while state.writer or state.waiting_writers > 0:
          state.cond.wait()
      except BaseException:
        self._put_state(key, state)
        raise
      state.readers += 1
    try:
      yield
    finally:
      with self._lock:
        state.readers -= 1
        self._put_state(key, state)
        if state.refs > 0 and state.readers == 0:
          state.cond.notify_all()

  @contextlib.contextmanager
  def write(self, key: _K) -> Iterator[None]:
    """Acquires an exclusive write lock for `key`."""
    with self._lock:
      state = self._get_state(key)
      state.waiting_writers += 1
      try:
        while state.writer or state.readers > 0:
          state.cond.wait()
      except BaseException:
        state.waiting_writers -= 1
        self._put_state(key, state)
        if state.refs > 0 and state.waiting_writers == 0 and not state.writer:
          state.cond.notify_all()
        raise
      state.waiting_writers -= 1
      state.writer = True
    try:
      yield
    finally:
      with self._lock:
        state.writer = False
        self._put_state(key, state)
        if state.refs > 0:
          state.cond.notify_all()
