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

#ifndef INTRINSIC_MIDDLEWARE_BUFFERS_BUFFER_INTERNAL_H_
#define INTRINSIC_MIDDLEWARE_BUFFERS_BUFFER_INTERNAL_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>

#include "zenoh.h"  // NOLINT(build/include_subdir)

namespace intrinsic {

class ImmutableBuffer;
class MutableBuffer;

namespace buffer_internal {

inline constexpr size_t kBufferAlignment = 256;

struct AlignedDeleter {
  void operator()(uint8_t* ptr) const noexcept {
    ::operator delete[](ptr, std::align_val_t{kBufferAlignment});
  }
};

using AlignedBytePtr = std::unique_ptr<uint8_t[], AlignedDeleter>;

// Allocates a `kBufferAlignment`-aligned (256-byte) host heap buffer of `size`
// uninitialized bytes. Returns nullptr if allocation fails.
// REQUIRES: `size > 0`.
[[nodiscard]] inline AlignedBytePtr AllocateAlignedBytes(size_t size) noexcept {
  auto* raw = static_cast<uint8_t*>(
      ::operator new[](size, std::align_val_t{kBufferAlignment}, std::nothrow));
  return AlignedBytePtr(raw);
}

// Move-only RAII wrapper around Zenoh's `z_owned_bytes_t` so payloads returned
// by `ToZenohBytes()` are always dropped on destruction unless consumed via
// `move()` (for example by `z_publisher_put` or `z_put`).
class OwnedZenohBytes {
 public:
  OwnedZenohBytes() noexcept;

  // Takes ownership of `bytes` (initialized by a Zenoh C API such as
  // `z_bytes_empty`, `z_bytes_from_buf`, or `z_bytes_from_shm`), leaving the
  // caller's `z_owned_bytes_t` in its null/gravestone state. If `bytes` is
  // `nullptr`, leaves `*this` in its empty (null/gravestone) state.
  explicit OwnedZenohBytes(z_moved_bytes_t* bytes) noexcept;

  OwnedZenohBytes(const OwnedZenohBytes&) = delete;
  OwnedZenohBytes& operator=(const OwnedZenohBytes&) = delete;

  OwnedZenohBytes(OwnedZenohBytes&& other) noexcept;
  OwnedZenohBytes& operator=(OwnedZenohBytes&& other) noexcept;

  ~OwnedZenohBytes();

  // Borrows the underlying Zenoh payload without transferring ownership.
  // Disallowed on rvalues because `z_loan()` returns a pointer into `*this`.
  [[nodiscard]] const z_loaned_bytes_t* loan() const& noexcept {
    return z_loan(bytes_);
  }
  const z_loaned_bytes_t* loan() const&& = delete;

  // Exposes a `z_moved_bytes_t*` handle for Zenoh C APIs (`z_publisher_put`,
  // `z_put`, `z_bytes_take`) that consume and gravestone the payload.
  // Disallowed on rvalues because `z_move()` returns a pointer into `*this`.
  [[nodiscard]] z_moved_bytes_t* move() & noexcept { return z_move(bytes_); }
  z_moved_bytes_t* move() && = delete;

 private:
  z_owned_bytes_t bytes_;
};

// Refcounted polymorphic backing-storage control block shared by
// `MutableBuffer` (`ref_count_ == 1` while uniquely owned) and
// `ImmutableBuffer` (shared via atomic `Retain()` / `Release()`). Concrete
// backing subclasses (such as the host heap control block, the adopted-buffer
// control block, or Zenoh shared-memory control blocks) override the
// virtual destructor so `Release()` frees backing-specific resources without
// reallocating a control block on freeze or exposing backend headers in public
// buffer headers.
struct BufferControlBlock {
  BufferControlBlock(const BufferControlBlock&) = delete;
  BufferControlBlock& operator=(const BufferControlBlock&) = delete;

  // Because Zenoh may invoke `Release()` on an arbitrary transport thread,
  // destructors must stay short-lived without unbounded waits or I/O (bounded
  // lock or Python GIL acquisition is permitted, provided callers do not hold
  // that lock or the GIL across blocking middleware calls), must not throw,
  // and must not re-enter Zenoh session, publisher, or subscription APIs
  // (dropping an owned SHM handle refcount via `z_drop()` is safe).
  virtual ~BufferControlBlock() = default;

  void Retain() noexcept { ref_count_.fetch_add(1, std::memory_order_relaxed); }

  void Release() noexcept {
    if (ref_count_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      delete this;
    }
  }

  // Returns true if this control block currently has a single owner. Uses
  // `memory_order_acquire` to synchronize with any other thread's prior
  // `Release()` (`memory_order_acq_rel`) before reclaiming mutable ownership.
  [[nodiscard]] bool IsUnique() const noexcept {
    return ref_count_.load(std::memory_order_acquire) == 1;
  }

  // Returns true if the underlying storage is writable and may be reclaimed as
  // a `MutableBuffer` via `PrivateAccessor::TryUnfreeze()`. Pure virtual so
  // every concrete subclass explicitly declares writability (for example, true
  // for heap/pooled allocators and false for read-only adopted `const void*`
  // storage so `TryUnfreeze()` never casts away constness).
  [[nodiscard]] virtual bool IsWritable() const noexcept = 0;

  // Invoked inside `PrivateAccessor::Freeze()` on each freeze transition while
  // this control block is uniquely owned (`IsUnique() == true`), before the
  // resulting `ImmutableBuffer` is returned. Not invoked for blocks passed
  // directly to `CreateAdoptedImmutableBuffer()` or
  // `CreateShmImmutableBuffer()`. Guaranteed to run at most once for SHM
  // (`is_shm == true`) or read-only (`IsWritable() == false`) blocks because
  // `TryUnfreeze()` rejects both; writable non-SHM blocks may invoke it again
  // after a `TryUnfreeze()` -> `Freeze()` cycle. Subclasses must not invalidate
  // the buffer's `data` pointer or `size`.
  virtual void OnFreeze() noexcept {}

  // Builds an owned Zenoh payload viewing `[data, data + size)` without copying
  // payload bytes. The default implementation returns an empty Zenoh payload
  // when `size == 0`, or retains this control block and borrows `[data, data +
  // size)` via `z_bytes_from_buf()` so the backing stays alive until Zenoh
  // drops the payload (see `~BufferControlBlock()` for destructor constraints
  // when Zenoh releases the final reference on a transport thread).
  //
  // Shared-memory subclasses override this to export full-span views via
  // `z_bytes_from_shm()` (cloning the underlying SHM handle so concurrent calls
  // across shared copies stay thread-safe) and delegate sub-views (such as
  // partial `Slice()` views) to `BufferControlBlock::ToZenohBytes()`. Returns
  // `std::nullopt` if Zenoh payload construction fails.
  [[nodiscard]] virtual std::optional<OwnedZenohBytes> ToZenohBytes(
      const uint8_t* data, size_t size) noexcept;

 protected:
  constexpr BufferControlBlock() noexcept = default;

 private:
  std::atomic<size_t> ref_count_{1};
};

struct PrivateAccessor {
  // Constructs a `MutableBuffer` owning `impl` and viewing `[data, data +
  // size)`.
  // REQUIRES: `impl != nullptr`, `impl->IsUnique()` (caller transfers unique
  // ownership), `data != nullptr`, and `data` is aligned to at least
  // `MutableBuffer::kAlignment`.
  [[nodiscard]] static MutableBuffer CreateMutableBuffer(
      uint8_t* data, size_t size, BufferControlBlock* impl,
      bool is_shm) noexcept;

  // Transfers ownership of a valid `MutableBuffer`'s control block and view
  // metadata into a new `ImmutableBuffer` in O(1) without heap allocation,
  // invoking `BufferControlBlock::OnFreeze()` while uniquely owned and
  // resetting `buffer` to the empty, invalid state.
  // REQUIRES: `buffer.valid() == true`.
  [[nodiscard]] static ImmutableBuffer Freeze(MutableBuffer&& buffer) noexcept;

  // Transfers ownership of a uniquely-owned, writable, non-SHM,
  // 256-byte-aligned `ImmutableBuffer` back into a writable `MutableBuffer` in
  // O(1) without copying payload bytes. Resets `buffer` to the empty, invalid
  // state on success; returns `std::nullopt` leaving `buffer` unmodified
  // otherwise.
  [[nodiscard]] static std::optional<MutableBuffer> TryUnfreeze(
      ImmutableBuffer& buffer) noexcept;

  // Constructs a non-SHM `ImmutableBuffer` owning `impl` and viewing `[data,
  // data + size)` without requiring `ImmutableBuffer::kAlignment` alignment.
  // REQUIRES: `impl != nullptr` and `data != nullptr`.
  [[nodiscard]] static ImmutableBuffer CreateAdoptedImmutableBuffer(
      const uint8_t* data, size_t size, BufferControlBlock* impl) noexcept;

  // Constructs an SHM-backed `ImmutableBuffer` (`is_shm() == true`) owning
  // `impl` and viewing `[data, data + size)`.
  // REQUIRES: `impl != nullptr`, `data != nullptr`, and `data` is aligned to at
  // least `ImmutableBuffer::kAlignment`.
  [[nodiscard]] static ImmutableBuffer CreateShmImmutableBuffer(
      const uint8_t* data, size_t size, BufferControlBlock* impl) noexcept;

  // Builds an owned Zenoh payload viewing `buffer`'s current slice
  // (`[buffer.data(), buffer.data() + buffer.size())`) without copying payload
  // bytes. Returns `std::nullopt` when `!buffer.valid()` or if Zenoh payload
  // construction fails.
  [[nodiscard]] static std::optional<OwnedZenohBytes> ToZenohBytes(
      const ImmutableBuffer& buffer) noexcept;
};

}  // namespace buffer_internal
}  // namespace intrinsic

#endif  // INTRINSIC_MIDDLEWARE_BUFFERS_BUFFER_INTERNAL_H_
