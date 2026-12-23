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

#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_internal.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "zenoh.h"  // NOLINT(build/include_subdir)

namespace intrinsic::buffer_internal {

extern "C" {

static void ReleaseFromZenoh(void* /*data*/, void* context) noexcept {
  if (context != nullptr) {
    static_cast<BufferControlBlock*>(context)->Release();
  }
}

}  // extern "C"

OwnedZenohBytes::OwnedZenohBytes() noexcept { z_internal_bytes_null(&bytes_); }

OwnedZenohBytes::OwnedZenohBytes(z_moved_bytes_t* bytes) noexcept {
  if (bytes != nullptr) {
    z_bytes_take(&bytes_, bytes);
  } else {
    z_internal_bytes_null(&bytes_);
  }
}

OwnedZenohBytes::OwnedZenohBytes(OwnedZenohBytes&& other) noexcept {
  z_bytes_take(&bytes_, z_move(other.bytes_));
}

OwnedZenohBytes& OwnedZenohBytes::operator=(OwnedZenohBytes&& other) noexcept {
  if (this != &other) {
    z_owned_bytes_t old_bytes;
    z_bytes_take(&old_bytes, z_move(bytes_));
    z_bytes_take(&bytes_, z_move(other.bytes_));
    z_bytes_drop(z_move(old_bytes));
  }
  return *this;
}

OwnedZenohBytes::~OwnedZenohBytes() { z_bytes_drop(z_move(bytes_)); }

std::optional<OwnedZenohBytes> BufferControlBlock::ToZenohBytes(
    const uint8_t* data, size_t size) noexcept {
  if (size == 0) {
    z_owned_bytes_t empty_bytes;
    z_bytes_empty(&empty_bytes);
    return std::optional<OwnedZenohBytes>(std::in_place, z_move(empty_bytes));
  }
  if (data == nullptr) {
    return std::nullopt;
  }
  Retain();
  z_owned_bytes_t borrowed_bytes;
  // `z_bytes_from_buf` takes a non-const `uint8_t*` in Zenoh's C API even
  // though `z_owned_bytes_t` only exposes read-only views.
  const z_result_t result =
      z_bytes_from_buf(&borrowed_bytes, const_cast<uint8_t*>(data), size,
                       &ReleaseFromZenoh, /*context=*/this);
  if (result != Z_OK) {
    Release();
    return std::nullopt;
  }
  return std::optional<OwnedZenohBytes>(std::in_place, z_move(borrowed_bytes));
}

}  // namespace intrinsic::buffer_internal
