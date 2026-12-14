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

#ifndef INTRINSIC_UTIL_GRPC_GENERIC_CHANNEL_CACHE_H_
#define INTRINSIC_UTIL_GRPC_GENERIC_CHANNEL_CACHE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>

#include "absl/base/thread_annotations.h"
#include "absl/hash/hash.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "grpc/grpc.h"
#include "grpcpp/channel.h"
#include "third_party/simple_lru_cache/simple_lru_cache_inl.h"

namespace intrinsic::internal {

// Default functor extracting a raw `grpc::Channel*` from
// `std::shared_ptr<grpc::Channel>`.
struct GrpcChannelGetter {
  grpc::Channel* operator()(
      const std::shared_ptr<grpc::Channel>& channel) const {
    return channel.get();
  }
};

// Thread-safe bounded LRU cache for gRPC channels (or lightweight wrappers
// around `grpc::Channel`), generic over the key and value types.
//
// `Key` must be equality-comparable and hashable by `absl::Hash<Key>`.
// `Value` must be copyable and nullable (e.g. `std::shared_ptr<grpc::Channel>`
// or `std::shared_ptr<intrinsic::Channel>`).
// `ChannelGetter` must be callable as `grpc::Channel*(const Value&)` and return
// the underlying `grpc::Channel` pointer used to detect `GRPC_CHANNEL_SHUTDOWN`
// entries. It is invoked while the cache lock is held, so it must be cheap and
// must not call back into the cache.
//
// Values whose channel is null or reports `GRPC_CHANNEL_SHUTDOWN` (e.g. all
// in-process channels) are never served from the cache.
template <typename Key, typename Value,
          typename ChannelGetter = GrpcChannelGetter>
class GenericChannelCache {
 public:
  // Constructs a cache holding at most `max_entries` entries and lazily
  // evicting idle entries after `max_idle_duration` on cache operations.
  // Passing `absl::InfiniteDuration()` (or a negative duration) disables idle
  // expiration; `max_entries == 0` disables caching.
  GenericChannelCache(size_t max_entries, absl::Duration max_idle_duration,
                      ChannelGetter channel_getter = ChannelGetter())
      : max_entries_(max_entries),
        channel_getter_(std::move(channel_getter)),
        cache_(static_cast<int64_t>(std::max<uint64_t>(
            1, std::min<uint64_t>(max_entries,
                                  std::numeric_limits<int64_t>::max())))) {
    if (max_idle_duration < absl::InfiniteDuration() &&
        max_idle_duration >= absl::ZeroDuration()) {
      cache_.setMaxIdleSeconds(absl::ToDoubleSeconds(max_idle_duration));
    }
  }

  GenericChannelCache(const GenericChannelCache&) = delete;
  GenericChannelCache& operator=(const GenericChannelCache&) = delete;
  GenericChannelCache(GenericChannelCache&&) = delete;
  GenericChannelCache& operator=(GenericChannelCache&&) = delete;

  ~GenericChannelCache() {
    absl::MutexLock lock(mutex_);
    cache_.clear();
  }

  // Returns the cached entry for `key`, or invokes `create_fn()` outside the
  // cache lock and caches the result if absent, idle-expired, or in
  // `GRPC_CHANNEL_SHUTDOWN` state. Errors and null values from `create_fn()`
  // are returned but not cached.
  //
  // Concurrent misses for the same key may each invoke `create_fn()`; the first
  // inserted result wins and the others are discarded.
  template <typename CreateFn>
  absl::StatusOr<Value> GetOrCreate(const Key& key, CreateFn&& create_fn) {
    if (max_entries_ == 0) {
      return create_fn();
    }
    {
      absl::MutexLock lock(mutex_);
      if (Value existing = LookupHealthyLocked(key); existing != nullptr) {
        return existing;
      }
    }

    absl::StatusOr<Value> created = create_fn();
    if (!created.ok() || *created == nullptr) {
      return created;
    }

    absl::MutexLock lock(mutex_);
    if (Value existing = LookupHealthyLocked(key); existing != nullptr) {
      return existing;
    }
    cache_.insert(key, new Value(*created), /*units=*/1);
    return created;
  }

  // Removes any cached entry matching `key`. No-op if absent or caching is
  // disabled.
  void Remove(const Key& key) {
    if (max_entries_ == 0) {
      return;
    }
    absl::MutexLock lock(mutex_);
    cache_.remove(key);
  }

  // Purges idle-expired entries and returns the current number of entries in
  // the cache.
  size_t Size() const {
    if (max_entries_ == 0) {
      return 0;
    }
    absl::MutexLock lock(mutex_);
    cache_.removeExpiredEntries();
    return static_cast<size_t>(cache_.entries());
  }

 private:
  using Cache =
      google::simple_lru_cache::SimpleLRUCache<Key, Value, absl::Hash<Key>>;

  Value LookupHealthyLocked(const Key& key)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
    {
      typename Cache::ScopedLookup lookup(&cache_, key);
      if (!lookup.found()) {
        return nullptr;
      }
      Value existing = *lookup.value();
      grpc::Channel* channel = channel_getter_(existing);
      if (channel != nullptr && channel->GetState(/*try_to_connect=*/false) !=
                                    GRPC_CHANNEL_SHUTDOWN) {
        return existing;
      }
    }
    cache_.remove(key);
    return nullptr;
  }

  const size_t max_entries_;
  ChannelGetter channel_getter_;
  // `mutable` so that `Size()` can purge idle-expired entries while `const`.
  mutable absl::Mutex mutex_;
  mutable Cache cache_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace intrinsic::internal

#endif  // INTRINSIC_UTIL_GRPC_GENERIC_CHANNEL_CACHE_H_
