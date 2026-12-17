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

#ifndef INTRINSIC_PLATFORM_PUBSUB_PYTHON_GIL_AWARE_PUBSUB_H_
#define INTRINSIC_PLATFORM_PUBSUB_PYTHON_GIL_AWARE_PUBSUB_H_

#include <functional>
#include <memory>
#include <optional>

#include "absl/base/thread_annotations.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/pooled_heap_buffer_allocator.h"
#include "intrinsic/platform/pubsub/pubsub.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_handle.h"

namespace intrinsic::pubsub {

// Per-`GilAwarePubSub` default host-heap buffer pool binding.
//
// `PooledHeapBufferAllocator` does not expose an options accessor and the
// Python `HeapBufferPool` wrapper stays private to `pubsub.cc`, so `options` is
// cached alongside `allocator` solely for Python property readback.
// Invariant: when stored in a present `std::optional<HeapBufferPoolBinding>`,
// `allocator` is always non-null.
struct HeapBufferPoolBinding {
  std::shared_ptr<PooledHeapBufferAllocator> allocator;
  PooledHeapBufferAllocator::Options options;
};

// Subclass of PubSub that can be used in Python (via PyBind).
//
// GilAwarePubSub overrides certain helper methods of the base class to make
// sure that GIL is acquired and released when necessary to avoid deadlocks and
// memory management issues. It also optionally stores a default
// `PooledHeapBufferAllocator` inherited by `key_value_store()` handles created
// from this `PubSub` instance.
class GilAwarePubSub : public PubSub {
 public:
  GilAwarePubSub() : PubSub() {}
  explicit GilAwarePubSub(absl::string_view participant_name)
      : PubSub(participant_name) {}
  explicit GilAwarePubSub(absl::string_view participant_name,
                          absl::string_view config)
      : PubSub(participant_name, config) {}
  GilAwarePubSub(const GilAwarePubSub&) = delete;
  GilAwarePubSub& operator=(const GilAwarePubSub&) = delete;

  [[nodiscard]] std::optional<HeapBufferPoolBinding> heap_buffer_pool() const;
  [[nodiscard]] std::shared_ptr<PooledHeapBufferAllocator>
  heap_buffer_pool_allocator() const;
  // Replaces the per-instance pool binding and returns any previously bound
  // allocator so the caller can drop it outside locks and without the GIL.
  [[nodiscard]] std::shared_ptr<PooledHeapBufferAllocator> SwapHeapBufferPool(
      std::optional<HeapBufferPoolBinding> pool);

 private:
  // Releases GIL while waiting for liveliness tokens.
  //
  // It unblocks other threads that need GIL. In particular, it unblocks threads
  // where callbacks are running. Unblocking those threads allows other features
  // that rely on callbacks (e.g. PubSub subscriptions) to run concurrently
  // with `LivelinessGetAllSynchronous`.
  void WaitForLivelinessTokens(std::function<void()> wait_fn) override;

  mutable absl::Mutex pool_mutex_;
  std::optional<HeapBufferPoolBinding> heap_buffer_pool_
      ABSL_GUARDED_BY(pool_mutex_);
};

}  // namespace intrinsic::pubsub

#endif  // INTRINSIC_PLATFORM_PUBSUB_PYTHON_GIL_AWARE_PUBSUB_H_
