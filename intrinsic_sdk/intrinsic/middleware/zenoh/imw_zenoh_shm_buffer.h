// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef INTRINSIC_MIDDLEWARE_ZENOH_IMW_ZENOH_SHM_BUFFER_H_
#define INTRINSIC_MIDDLEWARE_ZENOH_IMW_ZENOH_SHM_BUFFER_H_

#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "zenoh.h"  // NOLINT(build/include_subdir)

namespace intrinsic {

// Wraps an allocated Zenoh mutable shared-memory chunk in a `MutableBuffer`
// (`is_shm() == true`, `size() == z_shm_mut_len()`), taking ownership of
// `shm_mut` unconditionally (it is dropped on failure so callers never leak
// it). Returns an empty, invalid `MutableBuffer` (`valid() == false`) if
// `shm_mut` is null or empty, has null data or zero length, is not aligned to
// at least `MutableBuffer::kAlignment` (256 bytes), or if control-block
// allocation fails.
//
// Lifetime: the returned `MutableBuffer` (and any `ImmutableBuffer` frozen from
// it) safely outlives the Zenoh SHM provider that allocated `shm_mut`. Once
// frozen via `FreezeMutableBuffer()`, the internal control block finalizes
// `z_owned_shm_mut_t` into `z_owned_shm_t` via `OnFreeze()` so concurrent
// `ToZenohBytes()` calls export full-span views zero-copy via `z_shm_clone()`
// and `z_bytes_from_shm()` while partial `Slice()` views fall back to
// `z_bytes_from_buf()`. Because SHM buffers are not reclaimed in place,
// `UnfreezeOrCopy()` always copies into a fresh writable host `MutableBuffer`.
[[nodiscard]] MutableBuffer WrapZenohShmMut(
    z_moved_shm_mut_t* shm_mut) noexcept;

// Attempts to wrap a Zenoh SHM-backed `payload` in a read-only
// `ImmutableBuffer` (`is_shm() == true`) without copying bytes, cloning a
// shared reference to the underlying Zenoh SHM chunk (leaving `payload`
// intact). Returns an empty, invalid `ImmutableBuffer` (`valid() == false`) if
// `payload` is null or empty, is not backed by a single contiguous SHM slice
// matching `z_bytes_len(payload)`, is not aligned to at least
// `ImmutableBuffer::kAlignment` (256 bytes), or if control-block allocation
// fails.
//
// Lifetime: the returned `ImmutableBuffer` safely outlives both `payload` and
// the originating SHM provider. `UnfreezeOrCopy()` always copies into a fresh
// writable host `MutableBuffer`. Because the underlying POSIX SHM segment
// remains mapped by the remote publisher process, immutability holds by
// publisher convention rather than OS read-only enforcement; copy untrusted
// payloads before validating them.
//
// Note: `TryWrapZenohShm()` silently pre-filters fragmented or unaligned
// payloads via `z_bytes_get_slice_iterator()` before calling
// `z_bytes_as_loaned_shm()`, which avoids copying and suppresses Zenoh's
// internal `tracing::error!` log on those payloads. Because current zenoh-c
// exposes no silent SHM predicate, single-slice 256-byte-aligned non-SHM
// payloads arriving on an SHM-enabled session can still trigger that log during
// fallback; callers should still gate invocations on session SHM being enabled.
[[nodiscard]] ImmutableBuffer TryWrapZenohShm(
    const z_loaned_bytes_t* payload) noexcept;

}  // namespace intrinsic

#endif  // INTRINSIC_MIDDLEWARE_ZENOH_IMW_ZENOH_SHM_BUFFER_H_
