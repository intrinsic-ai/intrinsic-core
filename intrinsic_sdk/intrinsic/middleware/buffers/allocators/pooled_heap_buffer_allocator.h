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

#ifndef INTRINSIC_MIDDLEWARE_BUFFERS_ALLOCATORS_POOLED_HEAP_BUFFER_ALLOCATOR_H_
#define INTRINSIC_MIDDLEWARE_BUFFERS_ALLOCATORS_POOLED_HEAP_BUFFER_ALLOCATOR_H_

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"

namespace intrinsic {

// Opt-in, bounded, thread-safe host heap buffer allocator that pools large
// 256-byte-aligned allocations to avoid repeated OS `mmap`/`munmap` and page
// fault overhead under glibc `ptmalloc` or releasing TCMalloc.
//
// Pooling delegates directly to `HeapBufferAllocator::Instance()` when:
//   - Compiled under ASan, HWASan, MSan, or RTSan (TSan stays active).
//   - `tcmalloc_bypass_policy` matches the runtime TCMalloc configuration.
//   - `Options` disable caching (`max_cached_bytes == 0`,
//     `max_block_bytes == 0`, `idle_ttl <= absl::ZeroDuration()`, or
//     `min_pooled_bytes` exceeds `std::min(max_block_bytes,
//     max_cached_bytes)`).
//
// Scope instances to a long-lived client, service, or pipeline rather than per
// RPC. Keep the allocator alive during `Allocate()`; already-returned buffers
// safely outlive the pool and free their backing memory directly on release.
// Active pools retain up to `max_cached_bytes` (`N * max_cached_bytes` across
// `N` instances) and spawn one persistent background eviction thread on first
// pooled allocation when `idle_ttl` is finite (inheriting caller scheduling
// attributes via `PTHREAD_INHERIT_SCHED`). Instances are not fork-safe after
// the first `Allocate()`, and calls lock an internal mutex (not real-time
// safe).
class PooledHeapBufferAllocator final : public BufferAllocator {
 public:
  // Controls whether pooling delegates to `HeapBufferAllocator::Instance()`
  // when TCMalloc is linked into the process.
  enum class TcmallocBypassPolicy {
    // Bypass pooling only when TCMalloc is active and its background page
    // release rate is 0 bytes/sec (gperftools reports 0; use `kNeverBypass` to
    // force pooling under gperftools). Evaluated and frozen once on the first
    // `Allocate()` so `main()` can configure TCMalloc after pool construction.
    kBypassWhenNotReleasing,
    // Always bypass pooling whenever TCMalloc is detected.
    kBypassAlways,
    // Never bypass pooling for TCMalloc (sanitizer and option bypasses apply).
    kNeverBypass,
  };

  struct Options {
    // Hard cap on idle cached bytes (`0` disables pooling). In-flight buffers
    // do not count toward this cap.
    size_t max_cached_bytes = 256 * 1024 * 1024;
    // Minimum requested byte size eligible for pooling.
    size_t min_pooled_bytes = 4 * 1024 * 1024;
    // Maximum cached block capacity (`0` disables pooling); larger requests
    // delegate to heap.
    size_t max_block_bytes = 256 * 1024 * 1024;
    // Policy for automatically bypassing pooling when TCMalloc is active.
    TcmallocBypassPolicy tcmalloc_bypass_policy =
        TcmallocBypassPolicy::kBypassWhenNotReleasing;
    // Idle time before unused cached blocks are reclaimed back to the OS.
    // `absl::InfiniteDuration()` disables TTL eviction; `<= 0` disables
    // pooling.
    absl::Duration idle_ttl = absl::Seconds(30);
  };

  struct Stats {
    size_t cached_bytes = 0;
    size_t cached_blocks = 0;
    bool bypassed = false;
    uint64_t cache_hits = 0;
    uint64_t cache_misses = 0;
    uint64_t uncached_allocations = 0;
    bool operator==(const Stats&) const = default;
  };

  PooledHeapBufferAllocator();
  explicit PooledHeapBufferAllocator(Options options);
  PooledHeapBufferAllocator(const PooledHeapBufferAllocator&) = delete;
  PooledHeapBufferAllocator& operator=(const PooledHeapBufferAllocator&) =
      delete;
  ~PooledHeapBufferAllocator();

  // Allocates a 256-byte-aligned buffer (`is_shm() == false`). Blocks return to
  // the pool when the last `MutableBuffer`/`ImmutableBuffer` handle drops.
  [[nodiscard]] absl::StatusOr<MutableBuffer> Allocate(
      size_t size) const override;

  // Evicts idle cached blocks whose age reaches or exceeds `idle_ttl` and
  // returns total bytes freed.
  size_t TrimIdle() const;

  // Evicts all idle cached blocks immediately and returns total bytes freed.
  size_t TrimAll() const;

  // Returns a point-in-time snapshot of cache usage, bypass state, and counts.
  // Calling before the first `Allocate()` reports live bypass state without
  // freezing lazy initialization.
  [[nodiscard]] Stats GetStats() const;

 private:
  class PoolState;
  friend class PooledHeapBufferAllocatorTestPeer;

  struct InitParams {
    Options options;
    bool honor_sanitizer_bypass = true;
    absl::Duration (*monotonic_now)(void*) = nullptr;
    void* clock_context = nullptr;
    bool enable_sleeper = true;
    bool (*is_tcmalloc_active)(void*) = nullptr;
    size_t (*tcmalloc_release_rate_bytes_per_sec)(void*) = nullptr;
    void* probe_context = nullptr;
  };

  explicit PooledHeapBufferAllocator(InitParams init_params);

  // Detects TCMalloc (Google TCMalloc or gperftools) and Google TCMalloc's
  // background page release rate via ELF weak symbols without linking
  // `@tcmalloc`.
  [[nodiscard]] static bool IsTcmallocActive() noexcept;
  [[nodiscard]] static size_t TcmallocBackgroundReleaseBytesPerSec() noexcept;

  [[nodiscard]] bool ShouldBypassNow() const noexcept;
  [[nodiscard]] absl::Status EnsureInitialized() const;

  const InitParams init_params_;
  // Serializes lazy initialization using TSan-instrumented `absl::Mutex`
  // (avoiding uninstrumented `libc++.so` `std::call_once`). Once `initialized_`
  // is published with release semantics, hot-path methods never lock this.
  mutable absl::Mutex init_mutex_;
  mutable std::atomic<bool> initialized_{false};
  // Intrusively refcounted via inline TSan-instrumented atomics (avoiding
  // uninstrumented `libc++` `__release_weak` TSan false positives). Null when
  // bypassed, delegating directly to `HeapBufferAllocator::Instance()` with
  // zero pool state or background threads.
  mutable PoolState* state_ = nullptr;
  mutable std::atomic<uint64_t> cache_hits_{0};
  mutable std::atomic<uint64_t> cache_misses_{0};
  mutable std::atomic<uint64_t> uncached_allocations_{0};
};

}  // namespace intrinsic

#endif  // INTRINSIC_MIDDLEWARE_BUFFERS_ALLOCATORS_POOLED_HEAP_BUFFER_ALLOCATOR_H_
