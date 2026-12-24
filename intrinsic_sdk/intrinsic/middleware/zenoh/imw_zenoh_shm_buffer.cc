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

#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_shm_buffer.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>

#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_internal.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "zenoh.h"  // NOLINT(build/include_subdir)

namespace intrinsic {
namespace {

// Control block owning a Zenoh SHM buffer across its mutable and frozen states.
// Invariant: at most one of `shm_mut_` or `shm_` is live (non-gravestone), and
// `OnFreeze()` moves `shm_mut_` into `shm_` while uniquely owned.
class ZenohShmControlBlock final : public buffer_internal::BufferControlBlock {
 public:
  explicit ZenohShmControlBlock(z_moved_shm_mut_t* shm_mut) noexcept {
    z_internal_shm_null(&shm_);
    z_shm_mut_take(&shm_mut_, shm_mut);
  }

  explicit ZenohShmControlBlock(const z_loaned_shm_t* shm) noexcept {
    z_internal_shm_mut_null(&shm_mut_);
    z_shm_clone(&shm_, shm);
  }

  ~ZenohShmControlBlock() override {
    z_drop(z_move(shm_mut_));
    z_drop(z_move(shm_));
  }

  [[nodiscard]] bool IsWritable() const noexcept override { return false; }

  void OnFreeze() noexcept override {
    if (z_internal_check(shm_mut_)) {
      z_shm_from_mut(&shm_, z_move(shm_mut_));
    }
  }

  [[nodiscard]] std::optional<buffer_internal::OwnedZenohBytes> ToZenohBytes(
      const uint8_t* data, size_t size) noexcept override {
    if (!z_internal_check(shm_)) {
      return BufferControlBlock::ToZenohBytes(data, size);
    }
    const z_loaned_shm_t* const loaned = z_loan(shm_);
    if (data != z_shm_data(loaned) || size != z_shm_len(loaned)) {
      return BufferControlBlock::ToZenohBytes(data, size);
    }
    z_owned_shm_t cloned;
    z_shm_clone(&cloned, loaned);
    z_owned_bytes_t bytes;
    z_internal_bytes_null(&bytes);
    if (z_bytes_from_shm(&bytes, z_move(cloned)) != Z_OK) {
      z_drop(z_move(bytes));
      z_drop(z_move(cloned));
      return std::nullopt;
    }
    return std::optional<buffer_internal::OwnedZenohBytes>(std::in_place,
                                                           z_move(bytes));
  }

 private:
  z_owned_shm_mut_t shm_mut_;
  z_owned_shm_t shm_;
};

}  // namespace

MutableBuffer WrapZenohShmMut(z_moved_shm_mut_t* shm_mut) noexcept {
  if (shm_mut == nullptr) {
    return MutableBuffer();
  }
  z_owned_shm_mut_t owned;
  z_shm_mut_take(&owned, shm_mut);
  if (!z_internal_check(owned)) {
    return MutableBuffer();
  }

  z_loaned_shm_mut_t* const loaned = z_loan_mut(owned);
  uint8_t* const data = z_shm_mut_data_mut(loaned);
  const size_t size = z_shm_mut_len(loaned);
  if (data == nullptr || size == 0 ||
      (reinterpret_cast<uintptr_t>(data) % MutableBuffer::kAlignment) != 0) {
    z_drop(z_move(owned));
    return MutableBuffer();
  }

  auto* const control_block =
      new (std::nothrow) ZenohShmControlBlock(z_move(owned));
  if (control_block == nullptr) {
    z_drop(z_move(owned));
    return MutableBuffer();
  }
  return buffer_internal::PrivateAccessor::CreateMutableBuffer(
      data, size, control_block, /*is_shm=*/true);
}

ImmutableBuffer TryWrapZenohShm(const z_loaned_bytes_t* payload) noexcept {
  if (payload == nullptr) {
    return ImmutableBuffer();
  }
  const size_t payload_len = z_bytes_len(payload);
  if (payload_len == 0) {
    return ImmutableBuffer();
  }

  // Pre-filter fragmented or unaligned payloads via the zero-copy slice
  // iterator before `z_bytes_as_loaned_shm()` so non-matching payloads return
  // silently without copying or emitting Zenoh's `tracing::error!` log.
  z_bytes_slice_iterator_t slices = z_bytes_get_slice_iterator(payload);
  z_view_slice_t first_slice;
  z_view_slice_t extra_slice;
  if (!z_bytes_slice_iterator_next(&slices, &first_slice)) {
    return ImmutableBuffer();
  }
  const uint8_t* const slice_data = z_slice_data(z_loan(first_slice));
  if (slice_data == nullptr ||
      z_slice_len(z_loan(first_slice)) != payload_len ||
      (reinterpret_cast<uintptr_t>(slice_data) % ImmutableBuffer::kAlignment) !=
          0 ||
      z_bytes_slice_iterator_next(&slices, &extra_slice)) {
    return ImmutableBuffer();
  }

  const z_loaned_shm_t* loaned = nullptr;
  if (z_bytes_as_loaned_shm(payload, &loaned) != Z_OK || loaned == nullptr) {
    return ImmutableBuffer();
  }

  const uint8_t* const data = z_shm_data(loaned);
  const size_t size = z_shm_len(loaned);
  if (data != slice_data || size != payload_len) {
    return ImmutableBuffer();
  }

  auto* const control_block = new (std::nothrow) ZenohShmControlBlock(loaned);
  if (control_block == nullptr) {
    return ImmutableBuffer();
  }
  return buffer_internal::PrivateAccessor::CreateShmImmutableBuffer(
      data, size, control_block);
}

}  // namespace intrinsic
