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

#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/pooled_heap_buffer_allocator.h"

#ifdef __linux__
#include <pthread.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <iterator>
#include <list>
#include <memory>
#include <new>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "absl/base/config.h"
#include "absl/base/nullability.h"
#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_internal.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"

#if defined(__ELF__) && (defined(__GNUC__) || defined(__clang__))
extern "C" {
// Defined in google/tcmalloc (`tcmalloc/parameters.cc`), linked only when
// `@tcmalloc//tcmalloc` replaces `malloc`. Upstream
// `tcmalloc/internal_malloc_extension.h` declares this without `noexcept`
// returning `tcmalloc::MallocExtension::BytesPerSecond` (`enum class :
// size_t`); ELF platform psABIs (x86-64 System V, AArch64 AAPCS64) pass
// fixed-underlying-type enums in the same return register as `size_t`, so this
// `size_t` declaration is ABI-compatible (technically IFNDR per
// `[basic.link]/11`: GCC `-Wlto-type-mismatch` may warn under LTO, and an
// upstream underlying-type change would break ABI compatibility).
[[gnu::weak, gnu::visibility("default")]] size_t
MallocExtension_Internal_GetBackgroundReleaseRate();

// Defined in gperftools (`libtcmalloc.so` / `-ltcmalloc`).
[[gnu::weak, gnu::visibility("default")]] const char* tc_version(
    int* major, int* minor, const char** patch) noexcept;
}  // extern "C"
#endif

namespace intrinsic {
namespace {

using ::intrinsic::buffer_internal::AlignedBytePtr;
using ::intrinsic::buffer_internal::AllocateAlignedBytes;
using ::intrinsic::buffer_internal::BufferControlBlock;
using ::intrinsic::buffer_internal::PrivateAccessor;

using SteadyClock = std::chrono::steady_clock;
using SteadyTimePoint = SteadyClock::time_point;

// Bypass pooling under ASan/HWASan/MSan/RTSan; keep active under TSan.
#if defined(ABSL_HAVE_ADDRESS_SANITIZER) ||                              \
    defined(ABSL_HAVE_HWADDRESS_SANITIZER) ||                            \
    defined(ABSL_HAVE_MEMORY_SANITIZER) || defined(ADDRESS_SANITIZER) || \
    defined(MEMORY_SANITIZER) || defined(REALTIME_SANITIZER) ||          \
    ABSL_HAVE_FEATURE(realtime_sanitizer)
constexpr bool kBypassForSanitizer = true;
#else
constexpr bool kBypassForSanitizer = false;
#endif

// == Bucket Layout and Block Cache ============================================

struct EffectiveBounds {
  size_t min_pooled_bytes = 0;
  size_t max_block_bytes = 0;
};

EffectiveBounds ComputeEffectiveBounds(
    const PooledHeapBufferAllocator::Options& options) noexcept {
  return {
      .min_pooled_bytes = std::max<size_t>(options.min_pooled_bytes, size_t{1}),
      .max_block_bytes =
          std::min(options.max_block_bytes, options.max_cached_bytes),
  };
}

// Clamps a finite `absl::Duration` into non-negative `std::chrono::nanoseconds`
// without signed integer overflow.
std::chrono::nanoseconds ClampToSteadyNanoseconds(absl::Duration ttl) noexcept {
  if (ttl <= absl::ZeroDuration()) {
    return std::chrono::nanoseconds::zero();
  }
  const auto max_ns = std::chrono::nanoseconds::max();
  if (ttl >= absl::FromChrono(max_ns)) {
    return max_ns;
  }
  return std::chrono::nanoseconds(absl::ToInt64Nanoseconds(ttl));
}

SteadyTimePoint SafeAddTimeout(SteadyTimePoint now,
                               std::chrono::nanoseconds ttl) noexcept {
  if (ttl >= SteadyTimePoint::max() - now) {
    return SteadyTimePoint::max();
  }
  return now + ttl;
}

// Immutable quarter-octave geometric size classes (`1.0x`, `1.25x`, `1.5x`,
// `1.75x` per power of two) covering `[min_pooled_bytes, max_block_bytes]`
// with <= 25% worst-case slack and zero `size_t` overflow.
class BucketLayout {
 public:
  BucketLayout(size_t min_pooled_bytes, size_t max_block_bytes)
      : min_pooled_bytes_(min_pooled_bytes), max_block_bytes_(max_block_bytes) {
    size_t base = std::max<size_t>(std::bit_floor(min_pooled_bytes), size_t{4});
    while (base <= max_block_bytes) {
      const size_t quarter = base / 4;
      const size_t max_step =
          std::min<size_t>(3, (max_block_bytes - base) / quarter);
      for (size_t step = 0; step <= max_step; ++step) {
        const size_t candidate = base + step * quarter;
        if (candidate >= min_pooled_bytes) {
          capacities_.push_back(candidate);
        }
      }
      if (base > max_block_bytes / 2) {
        break;
      }
      base *= 2;
    }
    if (capacities_.empty() || capacities_.back() < max_block_bytes) {
      capacities_.push_back(max_block_bytes);
    }
  }

  size_t bucket_count() const noexcept { return capacities_.size(); }
  size_t capacity_of(size_t idx) const noexcept { return capacities_[idx]; }

  std::optional<size_t> FindBucketIndex(size_t size) const noexcept {
    if (size < min_pooled_bytes_ || size > max_block_bytes_) {
      return std::nullopt;
    }
    const auto it =
        std::lower_bound(capacities_.begin(), capacities_.end(), size);
    return static_cast<size_t>(std::distance(capacities_.begin(), it));
  }

 private:
  size_t min_pooled_bytes_;
  size_t max_block_bytes_;
  std::vector<size_t> capacities_;
};

struct PoolConfig {
  size_t max_cached_bytes;
  bool has_finite_ttl;
  std::chrono::nanoseconds idle_ttl_ns;
  BucketLayout buckets;
  absl::Duration (*monotonic_now)(void*) = nullptr;
  void* clock_context = nullptr;
  bool enable_sleeper = true;
};

struct LruEntry {
  size_t bucket_index;
  SteadyTimePoint expires_at;
  AlignedBytePtr storage;
};
using LruList = std::list<LruEntry>;

// Unsynchronized, bounded per-bucket LIFO cache with global oldest-first and
// monotonic TTL eviction. Caller holds `mutex_` on all calls and destroys
// `to_free` outside the lock so `munmap` never runs under contention.
class BlockCache {
 public:
  explicit BlockCache(const PoolConfig* absl_nonnull config)
      : config_(config), buckets_(config->buckets.bucket_count()) {}

  bool empty() const noexcept { return lru_.empty(); }
  size_t cached_bytes() const noexcept { return cached_bytes_; }
  size_t cached_blocks() const noexcept { return cached_blocks_; }
  SteadyTimePoint oldest_expiry() const noexcept {
    return lru_.front().expires_at;
  }

  AlignedBytePtr PopLifo(size_t bucket_index) noexcept {
    auto& bucket = buckets_[bucket_index];
    if (bucket.empty()) {
      return nullptr;
    }
    const LruList::iterator lru_it = bucket.back();
    bucket.pop_back();
    AlignedBytePtr storage = std::move(lru_it->storage);
    lru_.erase(lru_it);
    cached_bytes_ -= config_->buckets.capacity_of(bucket_index);
    --cached_blocks_;
    return storage;
  }

  // Splices evicted blocks onto `to_free`; returns `storage` on metadata OOM
  // so the caller frees outside `mutex_`.
  AlignedBytePtr Insert(AlignedBytePtr storage, size_t bucket_index,
                        SteadyTimePoint now,
                        LruList* absl_nonnull to_free) noexcept {
    const size_t capacity = config_->buckets.capacity_of(bucket_index);
    if (capacity > config_->max_cached_bytes) {
      return storage;
    }
    if (config_->has_finite_ttl && !lru_.empty()) {
      EvictExpired(now, to_free);
    }
    while (!lru_.empty() &&
           cached_bytes_ > config_->max_cached_bytes - capacity) {
      EvictOldest(to_free);
    }
    const SteadyTimePoint expires_at =
        config_->has_finite_ttl ? SafeAddTimeout(now, config_->idle_ttl_ns)
                                : SteadyTimePoint::max();
#if defined(__cpp_exceptions)
    try {
      lru_.emplace_back(LruEntry{bucket_index, expires_at, nullptr});
      const LruList::iterator lru_it = std::prev(lru_.end());
      buckets_[bucket_index].push_back(lru_it);
      lru_it->storage = std::move(storage);
    } catch (const std::bad_alloc&) {
      if (!lru_.empty() && lru_.back().storage == nullptr) {
        lru_.pop_back();
      }
      return storage;
    }
#else
    lru_.emplace_back(LruEntry{bucket_index, expires_at, std::move(storage)});
    buckets_[bucket_index].push_back(std::prev(lru_.end()));
#endif
    cached_bytes_ += capacity;
    ++cached_blocks_;
    return nullptr;
  }

  size_t EvictExpired(SteadyTimePoint now,
                      LruList* absl_nonnull to_free) noexcept {
    size_t freed_bytes = 0;
    while (!lru_.empty() && lru_.front().expires_at <= now) {
      freed_bytes += EvictOldest(to_free);
    }
    return freed_bytes;
  }

  size_t DrainAll(LruList* absl_nonnull to_free) noexcept {
    size_t freed_bytes = 0;
    while (!lru_.empty()) {
      freed_bytes += EvictOldest(to_free);
    }
    return freed_bytes;
  }

 private:
  size_t EvictOldest(LruList* absl_nonnull to_free) noexcept {
    const LruList::iterator oldest = lru_.begin();
    const size_t victim_idx = oldest->bucket_index;
    buckets_[victim_idx].pop_front();
    to_free->splice(to_free->end(), lru_, oldest);
    const size_t capacity = config_->buckets.capacity_of(victim_idx);
    cached_bytes_ -= capacity;
    --cached_blocks_;
    return capacity;
  }

  const PoolConfig* absl_nonnull config_;
  std::vector<std::deque<LruList::iterator>> buckets_;
  LruList lru_;
  size_t cached_bytes_ = 0;
  size_t cached_blocks_ = 0;
};

}  // namespace

// == PoolState ================================================================

class PooledHeapBufferAllocator::PoolState {
 public:
  struct AcquireResult {
    AlignedBytePtr storage;
    bool cache_hit = false;
  };

  class Ref {
   public:
    explicit Ref(PoolState* state) noexcept : state_(state) {
      if (state_ != nullptr) state_->Retain();
    }
    Ref(Ref&& other) noexcept : state_(std::exchange(other.state_, nullptr)) {}
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    Ref& operator=(Ref&&) = delete;
    ~Ref() {
      if (state_ != nullptr) state_->Release();
    }
    PoolState* get() const noexcept { return state_; }

   private:
    PoolState* state_;
  };

  class ControlBlock final : public BufferControlBlock {
   public:
    ControlBlock(AlignedBytePtr storage, size_t bucket_index,
                 Ref pool_state) noexcept
        : storage_(std::move(storage)),
          bucket_index_(bucket_index),
          pool_state_(std::move(pool_state)) {}
    ~ControlBlock() override {
      if (PoolState* state = pool_state_.get(); state != nullptr) {
        state->Return(std::move(storage_), bucket_index_);
      }
    }
    [[nodiscard]] bool IsWritable() const noexcept override { return true; }

   private:
    AlignedBytePtr storage_;
    size_t bucket_index_;
    Ref pool_state_;
  };

  explicit PoolState(PoolConfig config)
      : config_(std::move(config)), cache_(&config_) {}
  void Retain() noexcept { ref_count_.fetch_add(1, std::memory_order_relaxed); }
  void Release() noexcept {
    if (ref_count_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
  }
  std::optional<size_t> FindBucketIndex(size_t size) const noexcept {
    return config_.buckets.FindBucketIndex(size);
  }

  AcquireResult AcquireBlock(size_t bucket_index) {
    AlignedBytePtr storage;
    LruList to_free;
    {
      absl::MutexLock lock(mutex_);
      if (!closed_) {
        MaybeStartSleeperLocked();
        if (config_.has_finite_ttl && !cache_.empty()) {
          cache_.EvictExpired(Now(), &to_free);
        }
        storage = cache_.PopLifo(bucket_index);
      }
    }
    to_free.clear();
    if (storage != nullptr) {
      return {.storage = std::move(storage), .cache_hit = true};
    }
    const size_t capacity = config_.buckets.capacity_of(bucket_index);
    AlignedBytePtr fresh = AllocateAlignedBytes(capacity);
    if (fresh == nullptr && TrimAll() > 0) {
      fresh = AllocateAlignedBytes(capacity);
    }
    return {.storage = std::move(fresh), .cache_hit = false};
  }

  void Return(AlignedBytePtr storage, size_t bucket_index) noexcept {
    if (storage == nullptr) {
      return;
    }
    LruList to_free;
    AlignedBytePtr uncached;
    {
      absl::MutexLock lock(mutex_);
      if (closed_) {
        uncached = std::move(storage);
      } else {
        const SteadyTimePoint now =
            config_.has_finite_ttl ? Now() : SteadyTimePoint{};
        uncached =
            cache_.Insert(std::move(storage), bucket_index, now, &to_free);
        if (sleeper_waiting_for_work_ && !cache_.empty()) {
          sleeper_cv_.Signal();
        }
      }
    }
  }

  size_t TrimIdle() {
    if (!config_.has_finite_ttl) {
      return 0;
    }
    LruList to_free;
    size_t freed_bytes = 0;
    {
      absl::MutexLock lock(mutex_);
      if (!cache_.empty()) {
        freed_bytes = cache_.EvictExpired(Now(), &to_free);
      }
    }
    return freed_bytes;
  }

  size_t TrimAll() {
    LruList to_free;
    size_t freed_bytes = 0;
    {
      absl::MutexLock lock(mutex_);
      freed_bytes = cache_.DrainAll(&to_free);
    }
    return freed_bytes;
  }

  void FillCacheStats(
      PooledHeapBufferAllocator::Stats* absl_nonnull stats) const {
    absl::MutexLock lock(mutex_);
    stats->cached_bytes = cache_.cached_bytes();
    stats->cached_blocks = cache_.cached_blocks();
  }

  void Shutdown() noexcept {
    LruList to_free;
    std::unique_ptr<std::thread> sleeper_to_join;
    pid_t sleeper_pid = 0;
    {
      absl::MutexLock lock(mutex_);
      closed_ = true;
      cache_.DrainAll(&to_free);
      sleeper_to_join = std::move(sleeper_);
      sleeper_pid = sleeper_pid_;
      sleeper_cv_.SignalAll();
    }
    to_free.clear();
    if (sleeper_to_join == nullptr || !sleeper_to_join->joinable()) {
      return;
    }
    if (::getpid() != sleeper_pid) {
      // Forked child: parent's sleeper thread does not exist in this process.
      sleeper_to_join.release();
      return;
    }
    sleeper_to_join->join();
  }

 private:
  SteadyTimePoint Now() const noexcept {
    if (config_.monotonic_now != nullptr) {
      return SteadyTimePoint(ClampToSteadyNanoseconds(
          config_.monotonic_now(config_.clock_context)));
    }
    return SteadyClock::now();
  }

  void MaybeStartSleeperLocked() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
    if (!config_.enable_sleeper || !config_.has_finite_ttl ||
        sleeper_start_attempted_) {
      return;
    }
    sleeper_start_attempted_ = true;
#if defined(__cpp_exceptions)
    try {
      sleeper_ = std::make_unique<std::thread>(&PoolState::SleeperLoop, this);
      sleeper_pid_ = ::getpid();
    } catch (const std::exception&) {
      // Fall back to opportunistic TTL eviction; keep latched against retries.
    }
#else
    sleeper_ = std::make_unique<std::thread>(&PoolState::SleeperLoop, this);
    sleeper_pid_ = ::getpid();
#endif
  }

  void SleeperLoop() {
#ifdef __linux__
    // Best-effort Linux thread label for `top -H` and CPU profiles; omit
    // logging to keep this allocator target free of `absl/log` deps.
    static_cast<void>(::pthread_setname_np(::pthread_self(), "buf_pool_ttl"));
#endif
    while (true) {
      LruList to_free;
      {
        absl::MutexLock lock(mutex_);
        if (closed_) {
          return;
        }
        if (cache_.empty()) {
          sleeper_waiting_for_work_ = true;
          sleeper_cv_.Wait(&mutex_);
          sleeper_waiting_for_work_ = false;
          continue;
        }
        const SteadyTimePoint now = Now();
        const SteadyTimePoint next_expiry = cache_.oldest_expiry();
        if (next_expiry <= now) {
          cache_.EvictExpired(now, &to_free);
        } else {
          const auto remaining =
              std::chrono::duration_cast<std::chrono::nanoseconds>(next_expiry -
                                                                   now);
          sleeper_cv_.WaitWithTimeout(&mutex_, absl::FromChrono(remaining));
        }
      }
      // `to_free` destroys evicted blocks strictly outside `mutex_`.
    }
  }

  const PoolConfig config_;
  std::atomic<size_t> ref_count_{1};
  mutable absl::Mutex mutex_;
  absl::CondVar sleeper_cv_;
  BlockCache cache_ ABSL_GUARDED_BY(mutex_);
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  bool sleeper_waiting_for_work_ ABSL_GUARDED_BY(mutex_) = false;
  bool sleeper_start_attempted_ ABSL_GUARDED_BY(mutex_) = false;
  pid_t sleeper_pid_ ABSL_GUARDED_BY(mutex_) = 0;
  std::unique_ptr<std::thread> sleeper_ ABSL_GUARDED_BY(mutex_);
};

// == PooledHeapBufferAllocator ================================================

PooledHeapBufferAllocator::PooledHeapBufferAllocator()
    : PooledHeapBufferAllocator(Options{}) {}

PooledHeapBufferAllocator::PooledHeapBufferAllocator(Options options)
    : PooledHeapBufferAllocator(InitParams{.options = options}) {}

PooledHeapBufferAllocator::PooledHeapBufferAllocator(InitParams init_params)
    : init_params_(init_params) {}

PooledHeapBufferAllocator::~PooledHeapBufferAllocator() {
  if (state_ != nullptr) {
    state_->Shutdown();
    state_->Release();
  }
}

bool PooledHeapBufferAllocator::ShouldBypassNow() const noexcept {
  const Options& options = init_params_.options;
  const EffectiveBounds bounds = ComputeEffectiveBounds(options);
  if ((init_params_.honor_sanitizer_bypass && kBypassForSanitizer) ||
      bounds.max_block_bytes == 0 ||
      bounds.min_pooled_bytes > bounds.max_block_bytes ||
      options.idle_ttl <= absl::ZeroDuration()) {
    return true;
  }
  if (options.tcmalloc_bypass_policy == TcmallocBypassPolicy::kNeverBypass) {
    return false;
  }
  const bool tcmalloc_active =
      init_params_.is_tcmalloc_active != nullptr
          ? init_params_.is_tcmalloc_active(init_params_.probe_context)
          : IsTcmallocActive();
  if (!tcmalloc_active) {
    return false;
  }
  if (options.tcmalloc_bypass_policy == TcmallocBypassPolicy::kBypassAlways) {
    return true;
  }
  const size_t release_rate_bytes_per_sec =
      init_params_.tcmalloc_release_rate_bytes_per_sec != nullptr
          ? init_params_.tcmalloc_release_rate_bytes_per_sec(
                init_params_.probe_context)
          : TcmallocBackgroundReleaseBytesPerSec();
  return release_rate_bytes_per_sec == 0;
}

absl::Status PooledHeapBufferAllocator::EnsureInitialized() const {
  if (initialized_.load(std::memory_order_acquire)) {
    return absl::OkStatus();
  }
  // Initialize lazily on first `Allocate()` so services configuring TCMalloc's
  // release rate in `main()` do not freeze an early bypass decision. Uses
  // `absl::Mutex` instead of `std::call_once` for TSan visibility.
  absl::MutexLock lock(init_mutex_);
  if (initialized_.load(std::memory_order_relaxed)) {
    return absl::OkStatus();
  }
  if (!ShouldBypassNow()) {
    const auto make_config = [&]() {
      const Options& options = init_params_.options;
      const EffectiveBounds bounds = ComputeEffectiveBounds(options);
      const bool has_finite_ttl = options.idle_ttl != absl::InfiniteDuration();
      return PoolConfig{
          .max_cached_bytes = options.max_cached_bytes,
          .has_finite_ttl = has_finite_ttl,
          .idle_ttl_ns =
              has_finite_ttl
                  ? std::max(std::chrono::nanoseconds{1},
                             ClampToSteadyNanoseconds(options.idle_ttl))
                  : std::chrono::nanoseconds::zero(),
          .buckets =
              BucketLayout(bounds.min_pooled_bytes, bounds.max_block_bytes),
          .monotonic_now = init_params_.monotonic_now,
          .clock_context = init_params_.clock_context,
          .enable_sleeper = init_params_.enable_sleeper,
      };
    };
#if defined(__cpp_exceptions)
    try {
      state_ = new PoolState(make_config());
    } catch (const std::bad_alloc&) {
      return absl::ResourceExhaustedError(
          "Failed to initialize pooled heap buffer allocator");
    }
#else
    state_ = new (std::nothrow) PoolState(make_config());
    if (state_ == nullptr) {
      return absl::ResourceExhaustedError(
          "Failed to initialize pooled heap buffer allocator");
    }
#endif
  }
  initialized_.store(true, std::memory_order_release);
  return absl::OkStatus();
}

absl::StatusOr<MutableBuffer> PooledHeapBufferAllocator::Allocate(
    size_t size) const {
  if (absl::Status status = EnsureInitialized(); !status.ok()) {
    return status;
  }
  const std::optional<size_t> bucket_index = (state_ != nullptr && size > 0)
                                                 ? state_->FindBucketIndex(size)
                                                 : std::nullopt;
  if (!bucket_index.has_value()) {
    absl::StatusOr<MutableBuffer> buf =
        HeapBufferAllocator::Instance().Allocate(size);
    if (buf.ok()) {
      uncached_allocations_.fetch_add(1, std::memory_order_relaxed);
    }
    return buf;
  }
  PoolState::AcquireResult acquired = state_->AcquireBlock(*bucket_index);
  if (acquired.storage == nullptr) {
    return absl::ResourceExhaustedError(
        "Failed to allocate aligned pooled heap buffer");
  }
  uint8_t* const data = acquired.storage.get();
  // Per C++ [expr.new], if `new (std::nothrow)` returns nullptr, arguments are
  // not evaluated, so `acquired.storage` frees cleanly on exit.
  auto* impl = new (std::nothrow) PoolState::ControlBlock(
      std::move(acquired.storage), *bucket_index, PoolState::Ref(state_));
  if (impl == nullptr) {
    return absl::ResourceExhaustedError(
        "Failed to allocate MutableBuffer control block");
  }
  (acquired.cache_hit ? cache_hits_ : cache_misses_)
      .fetch_add(1, std::memory_order_relaxed);
  return PrivateAccessor::CreateMutableBuffer(data, size, impl,
                                              /*is_shm=*/false);
}

size_t PooledHeapBufferAllocator::TrimIdle() const {
  if (!initialized_.load(std::memory_order_acquire) || state_ == nullptr) {
    return 0;
  }
  return state_->TrimIdle();
}

size_t PooledHeapBufferAllocator::TrimAll() const {
  if (!initialized_.load(std::memory_order_acquire) || state_ == nullptr) {
    return 0;
  }
  return state_->TrimAll();
}

PooledHeapBufferAllocator::Stats PooledHeapBufferAllocator::GetStats() const {
  if (!initialized_.load(std::memory_order_acquire)) {
    return {.bypassed = ShouldBypassNow()};
  }
  Stats stats;
  stats.cache_hits = cache_hits_.load(std::memory_order_relaxed);
  stats.cache_misses = cache_misses_.load(std::memory_order_relaxed);
  stats.uncached_allocations =
      uncached_allocations_.load(std::memory_order_relaxed);
  if (state_ == nullptr) {
    stats.bypassed = true;
    return stats;
  }
  state_->FillCacheStats(&stats);
  return stats;
}

bool PooledHeapBufferAllocator::IsTcmallocActive() noexcept {
#if defined(__ELF__) && (defined(__GNUC__) || defined(__clang__))
  return (&MallocExtension_Internal_GetBackgroundReleaseRate != nullptr) ||
         (&tc_version != nullptr);
#else
  return false;
#endif
}

size_t
PooledHeapBufferAllocator::TcmallocBackgroundReleaseBytesPerSec() noexcept {
#if defined(__ELF__) && (defined(__GNUC__) || defined(__clang__))
  if (&MallocExtension_Internal_GetBackgroundReleaseRate != nullptr) {
    return MallocExtension_Internal_GetBackgroundReleaseRate();
  }
#endif
  return 0;
}

}  // namespace intrinsic
