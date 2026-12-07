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

#include "intrinsic/platform/pubsub/python/gil_aware_pubsub.h"

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/pytypes.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include "absl/synchronization/mutex.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/pooled_heap_buffer_allocator.h"

namespace intrinsic::pubsub {

std::optional<HeapBufferPoolBinding> GilAwarePubSub::heap_buffer_pool() const {
  absl::MutexLock lock(pool_mutex_);
  return heap_buffer_pool_;
}

std::shared_ptr<PooledHeapBufferAllocator>
GilAwarePubSub::heap_buffer_pool_allocator() const {
  absl::MutexLock lock(pool_mutex_);
  return heap_buffer_pool_.has_value() ? heap_buffer_pool_->allocator : nullptr;
}

std::shared_ptr<PooledHeapBufferAllocator> GilAwarePubSub::SwapHeapBufferPool(
    std::optional<HeapBufferPoolBinding> pool) {
  std::shared_ptr<PooledHeapBufferAllocator> previous;
  absl::MutexLock lock(pool_mutex_);
  if (heap_buffer_pool_.has_value()) {
    previous = std::move(heap_buffer_pool_->allocator);
  }
  heap_buffer_pool_ = std::move(pool);
  return previous;
}

void GilAwarePubSub::WaitForLivelinessTokens(std::function<void()> wait_fn) {
  pybind11::gil_scoped_release gil;
  wait_fn();
}

}  // namespace intrinsic::pubsub
