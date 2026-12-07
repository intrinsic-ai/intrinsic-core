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

#include "intrinsic/platform/pubsub/pubsub.h"

#include <pybind11/eval.h>
#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/pytypes.h>
#include <pybind11/stl.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/cleanup/cleanup.h"
#include "absl/container/flat_hash_map.h"
#include "absl/flags/parse.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "google/protobuf/message.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/pooled_heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_factory.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "intrinsic/platform/pubsub/kvstore.h"
#include "intrinsic/platform/pubsub/liveliness_query.h"
#include "intrinsic/platform/pubsub/publisher.h"
#include "intrinsic/platform/pubsub/python/gil_aware_pubsub.h"
#include "intrinsic/platform/pubsub/subscription.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_handle.h"
#include "intrinsic/util/status/status_macros.h"
#include "pybind11/cast.h"
#include "pybind11/native_enum.h"
#include "pybind11_abseil/absl_casters.h"
#include "pybind11_abseil/no_throw_status.h"
#include "pybind11_abseil/status_casters.h"
#include "pybind11_protobuf/native_proto_caster.h"

namespace intrinsic {
namespace pubsub {

namespace {

// WrapXXXXCallback functions wrap the given callback into the code that
// acquires GIL.
//
// The callback passed to the adapter must be able to be copied in a
// separate thread without copying the msg_callback.
// This allows the message callback to capture variables which
// are not possible (or safe) to copy in a separate thread. This is the
// case when the callback captures a python function, since those cannot
// be copied without holding the GIL, and the adapter thread executing the
// callback does not know to acquire the GIL. Using a shared pointer to
// own the adapter callback satisfies these requirements.
template <typename T>
SubscriptionOkCallback<T> WrapSubscriptionOkCallback(
    pybind11::object msg_callback) {
  SubscriptionOkCallback<T> message_callback = {};
  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb = std::move(msg_callback)](const T& msg) {
      pybind11::gil_scoped_acquire gil;
      try {
        // This will create a copy in the py proto caster
        py_msg_cb(msg);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in message callback: " << e.what();
      }
    };
  }
  return message_callback;
}

template <typename T>
SubscriptionOkExpandedCallback<T> WrapSubscriptionOkExpandedCallback(
    pybind11::object msg_callback) {
  SubscriptionOkExpandedCallback<T> message_callback = {};
  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb = std::move(msg_callback)](
                           absl::string_view topic, const T& msg) {
      pybind11::gil_scoped_acquire gil;
      try {
        // This will create a copy in the py proto caster
        py_msg_cb(topic, msg);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in message callback: " << e.what();
      }
    };
  }
  return message_callback;
}

DeletionCallback WrapDeletionCallback(pybind11::object del_callback) {
  DeletionCallback deletion_callback = {};
  if (del_callback && !del_callback.is_none()) {
    deletion_callback = [py_del_cb =
                             std::move(del_callback)](absl::string_view topic) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_del_cb(topic);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in deletion callback: " << e.what();
      }
    };
  }
  return deletion_callback;
}

SubscriptionErrorCallback WrapErrorCallback(pybind11::object err_callback) {
  SubscriptionErrorCallback error_callback = {};
  if (err_callback && !err_callback.is_none()) {
    error_callback = [py_err_cb = std::move(err_callback)](
                         absl::string_view packet, absl::Status error) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_err_cb(packet, pybind11::google::DoNotThrowStatus(error));
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in error callback: " << e.what();
      }
    };
  }
  return error_callback;
}

SubscriptionErrorExpandedCallback WrapErrorExpandedCallback(
    pybind11::object err_callback) {
  SubscriptionErrorExpandedCallback error_callback = {};
  if (err_callback && !err_callback.is_none()) {
    error_callback = [py_err_cb = std::move(err_callback)](
                         absl::string_view topic, absl::string_view packet,
                         absl::Status error) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_err_cb(topic, packet, pybind11::google::DoNotThrowStatus(error));
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in error callback: " << e.what();
      }
    };
  }
  return error_callback;
}

bool IsPythonRuntimeAlive() {
  if (!Py_IsInitialized()) {
    return false;
  }
#if PY_VERSION_HEX >= 0x030D0000
  return !Py_IsFinalizing();
#else
  return !_Py_IsFinalizing();
#endif
}

struct GilSafePyObjectDeleter {
  void operator()(pybind11::object* p) const {
    std::unique_ptr<pybind11::object> owned(p);
    if (!IsPythonRuntimeAlive()) {
      // Interpreter is finalized or finalizing; leak the Python reference
      // rather than acquiring the GIL or calling Py_DECREF during teardown.
      static_cast<void>(owned->release());
      return;
    }
    pybind11::gil_scoped_acquire gil;
    owned.reset();
  }
};

// Wraps a Python callable in a shared_ptr whose deleter acquires the GIL when
// destroyed from a non-Python thread (such as IMWZenoh's query completion,
// reaper, or session teardown threads).
std::shared_ptr<pybind11::object> MakeGilSafePyObject(pybind11::object obj) {
  return std::shared_ptr<pybind11::object>(new pybind11::object(std::move(obj)),
                                           GilSafePyObjectDeleter{});
}

KeyValueCallback WrapKeyValueCallback(pybind11::object cb) {
  if (!cb || cb.is_none()) {
    return [](absl::string_view key,
              std::unique_ptr<google::protobuf::Any> value) {};
  }
  return
      [py_cb = MakeGilSafePyObject(std::move(cb))](
          absl::string_view key, std::unique_ptr<google::protobuf::Any> value) {
        if (!IsPythonRuntimeAlive()) {
          return;
        }
        pybind11::gil_scoped_acquire gil;
        try {
          if (value) {
            (*py_cb)(key, *value);
          } else {
            (*py_cb)(key, pybind11::none());
          }
        } catch (const pybind11::error_already_set& e) {
          LOG(ERROR) << "Exception in KeyValueCallback: " << e.what();
        }
      };
}

OnDoneCallback WrapOnDoneCallback(pybind11::object cb) {
  if (!cb || cb.is_none()) {
    return [](absl::string_view key) {};
  }
  return [py_cb = MakeGilSafePyObject(std::move(cb))](absl::string_view key) {
    if (!IsPythonRuntimeAlive()) {
      return;
    }
    pybind11::gil_scoped_acquire gil;
    try {
      (*py_cb)();
    } catch (const pybind11::error_already_set& e) {
      LOG(ERROR) << "Exception in OnDoneCallback: " << e.what();
    }
  };
}

LivelinessCallback WrapLivelinessCallback(pybind11::object msg_callback) {
  LivelinessCallback message_callback = {};
  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb = std::move(msg_callback)](
                           absl::string_view key, bool alive) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_msg_cb(key, alive);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in liveliness callback: " << e.what();
      }
    };
  }
  return message_callback;
}

LivelinessGetCallback WrapLivelinessGetCallback(pybind11::object msg_callback) {
  LivelinessGetCallback message_callback = {};
  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb =
                            std::move(msg_callback)](absl::string_view key) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_msg_cb(key);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in liveliness get callback: " << e.what();
      }
    };
  }
  return message_callback;
}

LivelinessGetCallback WrapLivelinessGetOnDoneCallback(
    pybind11::object msg_callback) {
  LivelinessGetCallback message_callback = {};
  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb =
                            std::move(msg_callback)](absl::string_view key) {
      pybind11::gil_scoped_acquire gil;
      try {
        py_msg_cb(key);
      } catch (const pybind11::error_already_set& e) {
        LOG(ERROR) << "Exception in liveliness get on_done callback: "
                   << e.what();
      }
    };
  }
  return message_callback;
}

absl::StatusOr<Subscription> CreateSubscriptionWithConfig(
    GilAwarePubSub* self, absl::string_view topic, const TopicConfig& config,
    const google::protobuf::Message& exemplar, pybind11::object msg_callback,
    pybind11::object err_callback) {
  return self->CreateSubscription(
      topic, config, exemplar,
      WrapSubscriptionOkCallback<google::protobuf::Message>(msg_callback),
      WrapErrorCallback(err_callback));
}

absl::StatusOr<Subscription> CreateSubscription(
    GilAwarePubSub* self, absl::string_view topic,
    const google::protobuf::Message& exemplar, pybind11::object msg_callback,
    pybind11::object err_callback) {
  return CreateSubscriptionWithConfig(self, topic, TopicConfig{}, exemplar,
                                      std::move(msg_callback),
                                      std::move(err_callback));
}

absl::StatusOr<Subscription> CreateRawSubscription(
    GilAwarePubSub* self, absl::string_view topic, const TopicConfig& config,
    pybind11::object msg_callback) {
  // The callback passed to the adapter must be able to be copied in a
  // separate thread without copying the msg_callback.
  // This allows the message callback to capture variables which
  // are not possible (or safe) to copy in a separate thread. This is the
  // case when the callback captures a python function, since those cannot
  // be copied without holding the GIL, and the adapter thread executing the
  // callback does not know to acquire the GIL. Using a shared pointer to
  // own the adapter callback satisfies these requirements.

  SubscriptionOkCallback<intrinsic_proto::pubsub::PubSubPacket>
      message_callback = {};

  if (msg_callback && !msg_callback.is_none()) {
    message_callback = [py_msg_cb = std::move(msg_callback)](
                           const intrinsic_proto::pubsub::PubSubPacket& msg) {
      pybind11::gil_scoped_acquire gil;
      // This will create a copy in the py proto caster.
      // Note that this callback receives a `PubSubPacket`, but passes the
      // packet's payload to `msg_callback`.
      py_msg_cb(msg.payload());
    };
  }

  return self->CreateSubscription(topic, config, std::move(message_callback));
}

absl::StatusOr<Subscription> CreateRawKVStoreSubscription(
    KeyValueStore* self, absl::string_view key_expression,
    const TopicConfig& config, pybind11::object value_callback,
    pybind11::object del_callback) {
  return self->CreateSubscription(
      key_expression, config,
      WrapSubscriptionOkExpandedCallback<google::protobuf::Any>(value_callback),
      WrapDeletionCallback(del_callback));
}

absl::StatusOr<Subscription> CreateKVStoreSubscription(
    KeyValueStore* self, absl::string_view key_expression,
    const TopicConfig& config, const google::protobuf::Message& exemplar,
    pybind11::object value_callback, pybind11::object del_callback,
    pybind11::object err_callback) {
  return self->CreateSubscription(
      key_expression, config, exemplar,
      WrapSubscriptionOkExpandedCallback<google::protobuf::Message>(
          value_callback),
      WrapDeletionCallback(del_callback),
      WrapErrorExpandedCallback(err_callback));
}

template <typename T>
struct PyReleaseGilDeleter {
  void operator()(T* p) const {
    if (IsPythonRuntimeAlive() && PyGILState_Check()) {
      pybind11::gil_scoped_release release_gil;
      delete p;
    } else {
      delete p;
    }
  }
};

void ResetAllocatorReleasingGil(
    std::shared_ptr<PooledHeapBufferAllocator> allocator) noexcept {
  if (allocator == nullptr) {
    return;
  }
  if (IsPythonRuntimeAlive() && PyGILState_Check()) {
    pybind11::gil_scoped_release release_gil;
    allocator.reset();
  } else {
    allocator.reset();
  }
}

size_t ParseNonNegativeSize(pybind11::handle obj, const char* name) {
  if (PyBool_Check(obj.ptr())) {
    throw pybind11::type_error(
        absl::StrFormat("%s must be an int, not bool", name));
  }
  PyObject* indexed = PyNumber_Index(obj.ptr());
  if (indexed == nullptr) {
    throw pybind11::error_already_set();
  }
  pybind11::object owned =
      pybind11::reinterpret_steal<pybind11::object>(indexed);
  int overflow = 0;
  const long long signed_check =
      PyLong_AsLongLongAndOverflow(indexed, &overflow);
  if (signed_check == -1 && overflow == 0 && PyErr_Occurred()) {
    throw pybind11::error_already_set();
  }
  if (overflow < 0 || (overflow == 0 && signed_check < 0)) {
    throw pybind11::value_error(
        absl::StrFormat("%s must be non-negative", name));
  }
  const unsigned long long value = PyLong_AsUnsignedLongLong(indexed);
  if (value == static_cast<unsigned long long>(-1) && PyErr_Occurred()) {
    throw pybind11::error_already_set();
  }
  if (value >
      static_cast<unsigned long long>(std::numeric_limits<size_t>::max())) {
    PyErr_SetString(PyExc_OverflowError,
                    absl::StrFormat("%s exceeds size_t limit", name).c_str());
    throw pybind11::error_already_set();
  }
  return static_cast<size_t>(value);
}

absl::Duration ParseIdleTtl(pybind11::handle obj) {
  if (PyBool_Check(obj.ptr())) {
    throw pybind11::type_error("idle_ttl must be a float or int, not bool");
  }
  const double seconds = PyFloat_AsDouble(obj.ptr());
  if (seconds == -1.0 && PyErr_Occurred()) {
    throw pybind11::error_already_set();
  }
  if (std::isnan(seconds) || seconds < 0.0) {
    throw pybind11::value_error(
        "idle_ttl must be zero, positive, or float('inf')");
  }
  if (std::isinf(seconds)) {
    return absl::InfiniteDuration();
  }
  if (seconds == 0.0) {
    return absl::ZeroDuration();
  }
  const absl::Duration ttl = absl::Seconds(seconds);
  return ttl == absl::ZeroDuration() ? absl::Nanoseconds(1) : ttl;
}

struct HeapBufferPoolStats {
  PooledHeapBufferAllocator::Stats stats;

  std::string Repr() const {
    return absl::StrFormat(
        "HeapBufferPoolStats(cached_bytes=%zu, cached_blocks=%zu, bypassed=%s, "
        "cache_hits=%llu, cache_misses=%llu, uncached_allocations=%llu)",
        stats.cached_bytes, stats.cached_blocks,
        stats.bypassed ? "True" : "False",
        static_cast<unsigned long long>(stats.cache_hits),
        static_cast<unsigned long long>(stats.cache_misses),
        static_cast<unsigned long long>(stats.uncached_allocations));
  }
};

// Anonymous-namespace wrapper keeping `intrinsic::PooledHeapBufferAllocator`
// out of pybind11's global C++ type registry inside `pubsub.so`.
class HeapBufferPool {
 public:
  HeapBufferPool(std::shared_ptr<PooledHeapBufferAllocator> allocator,
                 PooledHeapBufferAllocator::Options options) noexcept
      : allocator_(std::move(allocator)), options_(options) {}

  const std::shared_ptr<PooledHeapBufferAllocator>& allocator() const noexcept {
    return allocator_;
  }
  const PooledHeapBufferAllocator::Options& options() const noexcept {
    return options_;
  }

  size_t max_cached_bytes() const noexcept { return options_.max_cached_bytes; }
  size_t min_pooled_bytes() const noexcept { return options_.min_pooled_bytes; }
  size_t max_block_bytes() const noexcept { return options_.max_block_bytes; }
  double idle_ttl() const noexcept {
    return absl::ToDoubleSeconds(options_.idle_ttl);
  }

  size_t TrimIdle() const { return allocator_->TrimIdle(); }
  size_t TrimAll() const { return allocator_->TrimAll(); }
  HeapBufferPoolStats GetStats() const {
    return HeapBufferPoolStats{.stats = allocator_->GetStats()};
  }

  std::string Repr() const {
    return absl::StrFormat(
        "HeapBufferPool(max_cached_bytes=%zu, min_pooled_bytes=%zu, "
        "max_block_bytes=%zu, idle_ttl=%g)",
        options_.max_cached_bytes, options_.min_pooled_bytes,
        options_.max_block_bytes, absl::ToDoubleSeconds(options_.idle_ttl));
  }

 private:
  std::shared_ptr<PooledHeapBufferAllocator> allocator_;
  PooledHeapBufferAllocator::Options options_;
};

using HeapBufferPoolPtr =
    std::unique_ptr<HeapBufferPool, PyReleaseGilDeleter<HeapBufferPool>>;

HeapBufferPoolPtr CreateHeapBufferPool(pybind11::handle max_cached_bytes,
                                       pybind11::handle min_pooled_bytes,
                                       pybind11::handle max_block_bytes,
                                       pybind11::handle idle_ttl) {
  PooledHeapBufferAllocator::Options options;
  options.max_cached_bytes =
      ParseNonNegativeSize(max_cached_bytes, "max_cached_bytes");
  options.min_pooled_bytes =
      ParseNonNegativeSize(min_pooled_bytes, "min_pooled_bytes");
  options.max_block_bytes =
      ParseNonNegativeSize(max_block_bytes, "max_block_bytes");
  options.idle_ttl = ParseIdleTtl(idle_ttl);
  return HeapBufferPoolPtr(new HeapBufferPool(
      std::make_shared<PooledHeapBufferAllocator>(options), options));
}

struct DefaultHeapBufferPoolState {
  absl::Mutex mutex;
  bool shutting_down ABSL_GUARDED_BY(mutex) = false;
  std::shared_ptr<PooledHeapBufferAllocator> allocator ABSL_GUARDED_BY(mutex);
  PooledHeapBufferAllocator::Options options ABSL_GUARDED_BY(mutex);
};

// Intentionally leaked singleton so mutex/state stay valid even after C++
// static destructors run; the underlying pool is drained and its sleeper thread
// is joined deterministically in `ShutdownDefaultHeapBufferPool()` via
// `atexit`.
DefaultHeapBufferPoolState* GetDefaultPoolState() {
  static auto* const kState = new DefaultHeapBufferPoolState();
  return kState;
}

std::shared_ptr<PooledHeapBufferAllocator> AcquireDefaultHeapBufferAllocator() {
  DefaultHeapBufferPoolState* state = GetDefaultPoolState();
  absl::MutexLock lock(state->mutex);
  if (state->shutting_down) {
    return nullptr;
  }
  if (state->allocator == nullptr) {
    state->options = PooledHeapBufferAllocator::Options{};
    state->allocator =
        std::make_shared<PooledHeapBufferAllocator>(state->options);
  }
  return state->allocator;
}

HeapBufferPoolPtr GetDefaultHeapBufferPool() {
  DefaultHeapBufferPoolState* state = GetDefaultPoolState();
  std::shared_ptr<PooledHeapBufferAllocator> allocator;
  PooledHeapBufferAllocator::Options options;
  {
    absl::MutexLock lock(state->mutex);
    if (state->shutting_down) {
      options.max_cached_bytes = 0;
      allocator = std::make_shared<PooledHeapBufferAllocator>(options);
      return HeapBufferPoolPtr(
          new HeapBufferPool(std::move(allocator), options));
    }
    if (state->allocator == nullptr) {
      state->options = PooledHeapBufferAllocator::Options{};
      state->allocator =
          std::make_shared<PooledHeapBufferAllocator>(state->options);
    }
    allocator = state->allocator;
    options = state->options;
  }
  return HeapBufferPoolPtr(new HeapBufferPool(std::move(allocator), options));
}

void SetDefaultHeapBufferPool(const HeapBufferPool& pool) {
  DefaultHeapBufferPoolState* state = GetDefaultPoolState();
  std::shared_ptr<PooledHeapBufferAllocator> previous;
  {
    absl::MutexLock lock(state->mutex);
    if (state->shutting_down) {
      return;
    }
    previous = std::exchange(state->allocator, pool.allocator());
    state->options = pool.options();
  }
  ResetAllocatorReleasingGil(std::move(previous));
}

void ShutdownDefaultHeapBufferPool() {
  DefaultHeapBufferPoolState* state = GetDefaultPoolState();
  std::shared_ptr<PooledHeapBufferAllocator> previous;
  {
    absl::MutexLock lock(state->mutex);
    state->shutting_down = true;
    previous = std::exchange(state->allocator, nullptr);
  }
  ResetAllocatorReleasingGil(std::move(previous));
}

struct BoundStorePoolState {
  absl::Mutex mutex;
  bool shutting_down ABSL_GUARDED_BY(mutex) = false;
  absl::flat_hash_map<const KeyValueStore*,
                      std::shared_ptr<PooledHeapBufferAllocator>>
      pools ABSL_GUARDED_BY(mutex);
};

std::atomic<size_t> g_bound_store_pool_count{0};

BoundStorePoolState* GetBoundStorePoolState() {
  static auto* const kState = new BoundStorePoolState();
  return kState;
}

void ShutdownBoundStorePools() {
  BoundStorePoolState* registry = GetBoundStorePoolState();
  absl::flat_hash_map<const KeyValueStore*,
                      std::shared_ptr<PooledHeapBufferAllocator>>
      drained;
  {
    absl::MutexLock lock(registry->mutex);
    registry->shutting_down = true;
    drained.swap(registry->pools);
    g_bound_store_pool_count.store(0, std::memory_order_release);
  }
  if (!drained.empty()) {
    if (IsPythonRuntimeAlive() && PyGILState_Check()) {
      pybind11::gil_scoped_release release_gil;
      drained.clear();
    } else {
      drained.clear();
    }
  }
}

std::shared_ptr<KeyValueStore> WrapKeyValueStoreWithPool(
    KeyValueStore kv, std::shared_ptr<PooledHeapBufferAllocator> pool) {
  auto owned_kv = std::make_unique<KeyValueStore>(std::move(kv));
  if (pool == nullptr) {
    return std::shared_ptr<KeyValueStore>(std::move(owned_kv));
  }
  KeyValueStore* raw_kv = owned_kv.get();
  BoundStorePoolState* registry = GetBoundStorePoolState();
  bool registered = false;
  {
    absl::MutexLock lock(registry->mutex);
    if (!registry->shutting_down) {
      registry->pools.insert_or_assign(raw_kv, std::move(pool));
      g_bound_store_pool_count.fetch_add(1, std::memory_order_release);
      registered = true;
    }
  }
  if (!registered) {
    ResetAllocatorReleasingGil(std::move(pool));
    return std::shared_ptr<KeyValueStore>(std::move(owned_kv));
  }
  return std::shared_ptr<KeyValueStore>(
      owned_kv.release(), [](KeyValueStore* ptr) {
        std::shared_ptr<PooledHeapBufferAllocator> detached;
        BoundStorePoolState* reg = GetBoundStorePoolState();
        {
          absl::MutexLock lock(reg->mutex);
          if (auto it = reg->pools.find(ptr); it != reg->pools.end()) {
            detached = std::move(it->second);
            reg->pools.erase(it);
            g_bound_store_pool_count.fetch_sub(1, std::memory_order_acq_rel);
          }
        }
        delete ptr;
        ResetAllocatorReleasingGil(std::move(detached));
      });
}

std::shared_ptr<PooledHeapBufferAllocator> ResolveHeapBufferAllocator(
    const KeyValueStore* self, const HeapBufferPool* override_pool) {
  if (override_pool != nullptr) {
    return override_pool->allocator();
  }
  if (g_bound_store_pool_count.load(std::memory_order_acquire) != 0) {
    BoundStorePoolState* registry = GetBoundStorePoolState();
    absl::MutexLock lock(registry->mutex);
    if (auto it = registry->pools.find(self); it != registry->pools.end()) {
      return it->second;
    }
  }
  return AcquireDefaultHeapBufferAllocator();
}

HeapBufferPoolPtr GetPubSubHeapBufferPool(const GilAwarePubSub* self) {
  std::optional<HeapBufferPoolBinding> binding = self->heap_buffer_pool();
  if (!binding.has_value() || binding->allocator == nullptr) {
    return nullptr;
  }
  return HeapBufferPoolPtr(
      new HeapBufferPool(std::move(binding->allocator), binding->options));
}

void SetPubSubHeapBufferPool(GilAwarePubSub* self, const HeapBufferPool* pool) {
  std::optional<HeapBufferPoolBinding> binding;
  if (pool != nullptr) {
    binding = HeapBufferPoolBinding{
        .allocator = pool->allocator(),
        .options = pool->options(),
    };
  }
  std::shared_ptr<PooledHeapBufferAllocator> previous =
      self->SwapHeapBufferPool(std::move(binding));
  ResetAllocatorReleasingGil(std::move(previous));
}

absl::StatusOr<std::shared_ptr<KeyValueStore>> CreateKeyValueStore(
    GilAwarePubSub* self, std::optional<std::string> prefix_override,
    const HeapBufferPool* buffer_pool) {
  INTR_ASSIGN_OR_RETURN(KeyValueStore kv,
                        self->KeyValueStore(std::move(prefix_override)));
  std::shared_ptr<PooledHeapBufferAllocator> bound =
      buffer_pool != nullptr ? buffer_pool->allocator()
                             : self->heap_buffer_pool_allocator();
  return WrapKeyValueStoreWithPool(std::move(kv), std::move(bound));
}

absl::StatusOr<std::shared_ptr<KeyValueStore>> CreateReplicationKVStore(
    GilAwarePubSub* self, const HeapBufferPool* buffer_pool) {
  return CreateKeyValueStore(self, std::string(intrinsic::kReplicationPrefix),
                             buffer_pool);
}

absl::StatusOr<KVQuery> GetAll(KeyValueStore* self, const std::string& key,
                               pybind11::object callback,
                               pybind11::object on_done) {
  KeyValueCallback wrapped_cb = WrapKeyValueCallback(std::move(callback));
  OnDoneCallback wrapped_done = WrapOnDoneCallback(std::move(on_done));
  pybind11::gil_scoped_release release_gil;
  return self->GetAll(key, std::move(wrapped_cb), std::move(wrapped_done));
}

absl::StatusOr<google::protobuf::Any> Get(KeyValueStore* self,
                                          const std::string& key, int timeout) {
  return self->Get<google::protobuf::Any>(key, absl::Seconds(timeout));
}

constexpr uint32_t kGilShutdownBit = uint32_t{1} << 31;
// Packs `kGilShutdownBit` (bit 31) with the count of active exact-`bytes`
// deleters (bits 0..30). Constant-initialized and trivially destructible so it
// stays valid even after C++ static destructors run while Zenoh's
// `NoDestructor` singleton threads are still alive.
constinit std::atomic<uint32_t> g_bytes_deleter_state{0};

void BeginBytesDeleterShutdownAndDrain() {
  uint32_t state = g_bytes_deleter_state.fetch_or(kGilShutdownBit,
                                                  std::memory_order_acq_rel) |
                   kGilShutdownBit;
  if (state == kGilShutdownBit) {
    return;
  }
  pybind11::gil_scoped_release release_gil;
  while (state != kGilShutdownBit) {
    g_bytes_deleter_state.wait(state, std::memory_order_acquire);
    state = g_bytes_deleter_state.load(std::memory_order_acquire);
  }
}

void DecrefExactBytesSafe(PyObject* raw_obj) noexcept {
  uint32_t state = g_bytes_deleter_state.load(std::memory_order_acquire);
  while ((state & kGilShutdownBit) == 0) {
    if (g_bytes_deleter_state.compare_exchange_weak(
            state, state + 1, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
      absl::Cleanup release = []() noexcept {
        if (g_bytes_deleter_state.fetch_sub(1, std::memory_order_acq_rel) ==
            (kGilShutdownBit | 1)) {
          g_bytes_deleter_state.notify_all();
        }
      };
      if (IsPythonRuntimeAlive()) {
        pybind11::gil_scoped_acquire gil;
        Py_DECREF(raw_obj);
      }
      return;
    }
  }
  // Interpreter shutdown has already started; leak the Python reference rather
  // than acquiring the GIL or calling Py_DECREF during finalization.
}

// Payloads smaller than 4 KiB are cheaper to copy under the GIL than to manage
// with a cross-thread GIL-acquiring deleter and transient PyThreadState on
// Zenoh worker threads.
constexpr size_t kZeroCopyBytesThreshold = 4096;

absl::StatusOr<ImmutableBuffer> AdoptExactPyBytesToImmutableBuffer(
    PyObject* raw_obj) {
  char* src = nullptr;
  Py_ssize_t len = 0;
  if (PyBytes_AsStringAndSize(raw_obj, &src, &len) != 0) {
    throw pybind11::error_already_set();
  }
  if (len < 0) {
    return absl::InvalidArgumentError("Negative Py_buffer byte length");
  }
  const size_t size = static_cast<size_t>(len);
  if (size == 0) {
    return AdoptImmutableBuffer(/*data=*/nullptr, /*size=*/0,
                                /*deleter=*/nullptr);
  }
  if (size < kZeroCopyBytesThreshold) {
    return CopyToImmutableBuffer(src, size);
  }
  // Exact Python `bytes` are immutable and have move-stable storage, so retain
  // a reference and adopt zero-copy. `AdoptImmutableBuffer` invokes the deleter
  // immediately on validation or control-block allocation failure, and
  // `DecrefExactBytesSafe` is safe both re-entrantly under the GIL and from
  // Zenoh worker threads racing with interpreter shutdown.
  Py_INCREF(raw_obj);
  return AdoptImmutableBuffer(
      src, size, [raw_obj]() noexcept { DecrefExactBytesSafe(raw_obj); });
}

const BufferAllocator& EffectiveAllocator(
    const BufferAllocator* pool_owner) noexcept {
  if (pool_owner != nullptr) {
    return *pool_owner;
  }
  return HeapBufferAllocator::Instance();
}

std::optional<ImmutableBuffer> TryShareExactRawBuffer(
    const pybind11::buffer& value);

absl::StatusOr<ImmutableBuffer> PyBufferToImmutableBuffer(
    const KeyValueStore* store, const pybind11::buffer& value,
    const HeapBufferPool* buffer_pool) {
  PyObject* const raw_obj = value.ptr();
  if (PyBytes_CheckExact(raw_obj)) {
    return AdoptExactPyBytesToImmutableBuffer(raw_obj);
  }
  if (std::optional<ImmutableBuffer> shared = TryShareExactRawBuffer(value);
      shared.has_value()) {
    return std::move(*shared);
  }

  Py_buffer view;
  if (PyObject_GetBuffer(raw_obj, &view, PyBUF_FULL_RO) != 0) {
    throw pybind11::error_already_set();
  }
  absl::Cleanup release_view = [&view] { PyBuffer_Release(&view); };
  if (view.len < 0) {
    return absl::InvalidArgumentError("Negative Py_buffer byte length");
  }
  const size_t size = static_cast<size_t>(view.len);
  if (PyBuffer_IsContiguous(&view, 'C')) {
    // Matches CPython's buffer-I/O convention (`socket.send`, `file.write`):
    // `PyObject_GetBuffer` prevents resizing/reallocation while exported, and
    // callers must not mutate the buffer in place concurrently with `set_raw`.
    // Releasing the GIL across resolution, allocation, and `std::memcpy` keeps
    // mutex contention, page faults, and any last-ref pool teardown off the
    // GIL. Inner scope re-acquires the GIL before `release_view` calls
    // `PyBuffer_Release(&view)`.
    pybind11::gil_scoped_release release_gil;
    std::shared_ptr<PooledHeapBufferAllocator> pool_owner =
        ResolveHeapBufferAllocator(store, buffer_pool);
    return CopyToImmutableBuffer(view.buf, size,
                                 EffectiveAllocator(pool_owner.get()));
  }
  absl::StatusOr<MutableBuffer> buffer;
  absl::Cleanup release_buffer = [&buffer] {
    if (buffer.ok() && buffer->valid()) {
      MutableBuffer to_drop = std::move(*buffer);
      if (IsPythonRuntimeAlive() && PyGILState_Check()) {
        pybind11::gil_scoped_release release_gil;
        to_drop = MutableBuffer();
      }
    }
  };
  {
    pybind11::gil_scoped_release release_gil;
    std::shared_ptr<PooledHeapBufferAllocator> pool_owner =
        ResolveHeapBufferAllocator(store, buffer_pool);
    buffer = AllocateMutableBuffer(size, EffectiveAllocator(pool_owner.get()));
  }
  INTR_RETURN_IF_ERROR(buffer.status());
  if (size > 0 &&
      PyBuffer_ToContiguous(buffer->data(), &view, view.len, 'C') != 0) {
    throw pybind11::error_already_set();
  }
  return FreezeMutableBuffer(std::move(*buffer));
}

absl::Status SetRaw(KeyValueStore* self, absl::string_view key,
                    const pybind11::buffer& value,
                    const HeapBufferPool* buffer_pool) {
  INTR_ASSIGN_OR_RETURN(ImmutableBuffer buffer,
                        PyBufferToImmutableBuffer(self, value, buffer_pool));
  pybind11::gil_scoped_release release_gil;
  return self->SetRaw(key, std::move(buffer));
}

absl::Status SetRawWithVerification(
    KeyValueStore* self, absl::string_view key, const pybind11::buffer& value,
    const KeyValueStore::SetWithVerificationOptions& options,
    const HeapBufferPool* buffer_pool) {
  if (options.timeout <= absl::ZeroDuration() ||
      options.timeout == absl::InfiniteDuration()) {
    return absl::InvalidArgumentError(
        "SetWithVerificationOptions::timeout must be positive");
  }
  INTR_ASSIGN_OR_RETURN(ImmutableBuffer buffer,
                        PyBufferToImmutableBuffer(self, value, buffer_pool));
  pybind11::gil_scoped_release release_gil;
  return self->SetRawWithVerification(key, std::move(buffer), options);
}

absl::StatusOr<pybind11::bytes> ImmutableBufferToPyBytes(
    const ImmutableBuffer& buffer) {
  const size_t size = buffer.size();
  if (size > static_cast<size_t>(std::numeric_limits<Py_ssize_t>::max())) {
    return absl::ResourceExhaustedError(
        "Raw payload exceeds Python bytes size limit");
  }
  PyObject* py_bytes =
      PyBytes_FromStringAndSize(nullptr, static_cast<Py_ssize_t>(size));
  if (py_bytes == nullptr) {
    throw pybind11::error_already_set();
  }
  pybind11::bytes result =
      pybind11::reinterpret_steal<pybind11::bytes>(py_bytes);
  if (size > 0) {
    const void* src = buffer.data();
    if (src == nullptr) {
      return absl::InternalError(
          "Non-empty ImmutableBuffer has null data pointer");
    }
    char* dst = PyBytes_AS_STRING(py_bytes);
    pybind11::gil_scoped_release release_gil;
    std::memcpy(dst, src, size);
  }
  return result;
}

class RawBuffer {
 public:
  explicit RawBuffer(ImmutableBuffer buffer) noexcept
      : buffer_(std::move(buffer)) {}
  RawBuffer(const RawBuffer&) = delete;
  RawBuffer& operator=(const RawBuffer&) = delete;
  RawBuffer(RawBuffer&&) noexcept = default;
  RawBuffer& operator=(RawBuffer&&) noexcept = default;
  ~RawBuffer() = default;

  size_t size() const noexcept { return buffer_.size(); }
  const ImmutableBuffer& buffer() const noexcept { return buffer_; }

  pybind11::buffer_info BufferInfo() const {
    static const uint8_t kEmpty = 0;
    const size_t size = buffer_.size();
    if (size > static_cast<size_t>(std::numeric_limits<Py_ssize_t>::max())) {
      throw std::overflow_error("Raw payload exceeds Python buffer size limit");
    }
    const uint8_t* ptr = size > 0 ? buffer_.data() : &kEmpty;
    if (ptr == nullptr) {
      throw std::runtime_error(
          "Non-empty ImmutableBuffer has null data pointer");
    }
    return pybind11::buffer_info(
        const_cast<uint8_t*>(ptr),
        /*itemsize=*/sizeof(uint8_t),
        pybind11::format_descriptor<uint8_t>::format(),
        /*ndim=*/1,
        /*shape=*/{static_cast<pybind11::ssize_t>(size)},
        /*strides=*/{static_cast<pybind11::ssize_t>(sizeof(uint8_t))},
        /*readonly=*/true);
  }

  absl::StatusOr<pybind11::bytes> ToBytes() const {
    return ImmutableBufferToPyBytes(buffer_);
  }

 private:
  ImmutableBuffer buffer_;
};

std::optional<ImmutableBuffer> TryShareExactRawBuffer(
    const pybind11::buffer& value) {
  if (value.get_type().is(pybind11::type::of<RawBuffer>())) {
    return value.cast<const RawBuffer&>().buffer();
  }
  return std::nullopt;
}

absl::StatusOr<pybind11::bytes> GetRaw(KeyValueStore* self,
                                       absl::string_view key, double timeout,
                                       const HeapBufferPool* buffer_pool) {
  if (!std::isfinite(timeout) || timeout < 0.0) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  absl::StatusOr<ImmutableBuffer> buffer;
  absl::Cleanup release_buffer = [&buffer] {
    if (buffer.ok()) {
      ImmutableBuffer to_drop = std::move(*buffer);
      if (IsPythonRuntimeAlive() && PyGILState_Check()) {
        pybind11::gil_scoped_release release_gil;
        to_drop = ImmutableBuffer();
      }
    }
  };
  {
    pybind11::gil_scoped_release release_gil;
    std::shared_ptr<PooledHeapBufferAllocator> pool_owner =
        ResolveHeapBufferAllocator(self, buffer_pool);
    buffer = self->GetRaw(key, absl::Seconds(timeout),
                          EffectiveAllocator(pool_owner.get()));
  }
  if (!buffer.ok()) {
    return buffer.status();
  }
  return ImmutableBufferToPyBytes(*buffer);
}

absl::StatusOr<RawBuffer> GetRawBuffer(KeyValueStore* self,
                                       absl::string_view key, double timeout,
                                       const HeapBufferPool* buffer_pool) {
  if (!std::isfinite(timeout) || timeout < 0.0) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  std::shared_ptr<PooledHeapBufferAllocator> pool_owner =
      ResolveHeapBufferAllocator(self, buffer_pool);
  INTR_ASSIGN_OR_RETURN(ImmutableBuffer buffer,
                        self->GetRaw(key, absl::Seconds(timeout),
                                     EffectiveAllocator(pool_owner.get())));
  const size_t size = buffer.size();
  if (size > static_cast<size_t>(std::numeric_limits<Py_ssize_t>::max())) {
    return absl::ResourceExhaustedError(
        "Raw payload exceeds Python buffer size limit");
  }
  if (size > 0 && buffer.data() == nullptr) {
    return absl::InternalError(
        "Non-empty ImmutableBuffer has null data pointer");
  }
  return RawBuffer(std::move(buffer));
}

void ShutdownPythonRuntime() {
  BeginBytesDeleterShutdownAndDrain();
  ShutdownBoundStorePools();
  ShutdownDefaultHeapBufferPool();
}

absl::StatusOr<std::vector<std::string>> ListAllKeys(KeyValueStore* self,
                                                     int timeout) {
  return self->ListAllKeys(absl::Seconds(timeout));
}

absl::StatusOr<std::vector<std::string>> ListAllGlobalKeys(KeyValueStore* self,
                                                           int timeout) {
  return self->ListAllGlobalKeys(absl::Seconds(timeout));
}

absl::StatusOr<std::vector<std::string>> ListAllOnpremKeys(
    KeyValueStore* self, const std::string& workcell_name, int timeout) {
  return self->ListAllOnpremKeys(workcell_name, absl::Seconds(timeout));
}

absl::Status AdminCloudCopy(KeyValueStore* self, const std::string& source_key,
                            const std::string& target_key, int timeout) {
  return self->AdminCloudCopy(source_key, target_key, absl::Seconds(timeout));
}

absl::StatusOr<absl::flat_hash_map<std::string, google::protobuf::Any>>
GetAllSynchronous(KeyValueStore* self, const std::string& keyexpr,
                  int timeout) {
  return self->GetAllSynchronous(keyexpr, absl::Seconds(timeout));
}

absl::StatusOr<std::string> GetWorkcellReplicationNamespace(KeyValueStore* self,
                                                            int timeout) {
  return self->GetWorkcellReplicationNamespace(absl::Seconds(timeout));
}

std::string MakeKey(pybind11::args args) {
  std::vector<std::string> parts;
  parts.reserve(args.size());

  for (const auto& arg : args) {
    parts.push_back(arg.cast<std::string>());
  }

  return KeyValueStore::MakeKeyFromVector(parts);
}

absl::Status DeclareLivelinessToken(GilAwarePubSub* self,
                                    absl::string_view keyexpr) {
  return self->DeclareLivelinessToken(keyexpr);
}

absl::Status DropLivelinessToken(GilAwarePubSub* self,
                                 absl::string_view keyexpr) {
  return self->DropLivelinessToken(keyexpr);
}

absl::StatusOr<LivelinessSubscription> CreateLivelinessSubscription(
    GilAwarePubSub* self, absl::string_view keyexpr,
    bool notify_about_existing_tokens, pybind11::object callback) {
  return self->CreateLivelinessSubscription(
      keyexpr, notify_about_existing_tokens, WrapLivelinessCallback(callback));
}

absl::StatusOr<LivelinessQuery> LivelinessGet(GilAwarePubSub* self,
                                              absl::string_view keyexpr,
                                              pybind11::object callback,
                                              pybind11::object on_done) {
  return self->LivelinessGet(keyexpr, WrapLivelinessGetCallback(callback),
                             WrapLivelinessGetOnDoneCallback(on_done));
}

absl::StatusOr<std::vector<std::string>> LivelinessGetAllSynchronous(
    GilAwarePubSub* self, absl::string_view keyexpr) {
  return self->LivelinessGetAllSynchronous(keyexpr);
}

void ParseCommandLine(const std::vector<std::string>& args) {
  std::vector<char*> argv_c;
  for (const auto& arg : args) {
    argv_c.push_back(const_cast<char*>(arg.c_str()));
  }
  int argc_c = argv_c.size();
  char** argv_c_ptr = argv_c.data();

  absl::ParseCommandLine(argc_c, argv_c_ptr);
}

struct PySubscriptionDeleter {
  void operator()(Subscription* s) {
    // To avoid deadlock, the call to Zenoh.imw_destroy_subscription() needs
    // to happen with the GIL released. Otherwise, the GIL and the internal
    // callback mutex are potentially locked in opposite order by this thread
    // and the Zenoh callback thread pool, which can deadlock, especially on
    // high-frequency topics.
    {
      pybind11::gil_scoped_release release_gil;
      s->Unsubscribe();
    }

    // The Python GIL will be re-acquired now that the previous scoped_release
    // has disappeared. With the re-acquired GIL, we can safely delete the
    // subscription_data_ struct in Subscription, which contains the Python
    // callback object. A deadlock can no longer occur, because a message
    // callback will no longer occur because the remainder of the destruction
    // call chain is holding the GIL.
    delete s;
  }
};

struct PyLivelinessSubscriptionDeleter {
  void operator()(LivelinessSubscription* s) {
    // To avoid deadlock, the call to Zenoh.imw_destroy_subscription() needs
    // to happen with the GIL released. Otherwise, the GIL and the internal
    // callback mutex are potentially locked in opposite order by this thread
    // and the Zenoh callback thread pool, which can deadlock, especially on
    // high-frequency topics.
    {
      pybind11::gil_scoped_release release_gil;
      s->Unsubscribe();
    }

    // The Python GIL will be re-acquired now that the previous scoped_release
    // has disappeared. With the re-acquired GIL, we can safely delete the
    // subscription_data_ struct in Subscription, which contains the Python
    // callback object. A deadlock can no longer occur, because a message
    // callback will no longer occur because the remainder of the destruction
    // call chain is holding the GIL.
    delete s;
  }
};

}  // namespace

PYBIND11_MODULE(pubsub, m) {
  pybind11::google::ImportStatusModule();
  pybind11_protobuf::ImportNativeProtoCasters();

  // Gate background exact-`bytes` deleters and drain/join default and
  // store-bound heap buffer pools before `Py_FinalizeEx()` sets
  // `_PyRuntime._finalizing`.
  pybind11::module_::import("atexit").attr("register")(
      pybind11::cpp_function(&ShutdownPythonRuntime));

  pybind11::class_<HeapBufferPoolStats>(
      m, "HeapBufferPoolStats",
      "Point-in-time snapshot of HeapBufferPool cache usage and counters.")
      .def_property_readonly(
          "cached_bytes",
          [](const HeapBufferPoolStats& s) { return s.stats.cached_bytes; })
      .def_property_readonly(
          "cached_blocks",
          [](const HeapBufferPoolStats& s) { return s.stats.cached_blocks; })
      .def_property_readonly(
          "bypassed",
          [](const HeapBufferPoolStats& s) { return s.stats.bypassed; })
      .def_property_readonly(
          "cache_hits",
          [](const HeapBufferPoolStats& s) { return s.stats.cache_hits; })
      .def_property_readonly(
          "cache_misses",
          [](const HeapBufferPoolStats& s) { return s.stats.cache_misses; })
      .def_property_readonly("uncached_allocations",
                             [](const HeapBufferPoolStats& s) {
                               return s.stats.uncached_allocations;
                             })
      .def("__eq__",
           [](const HeapBufferPoolStats& self,
              pybind11::handle other) -> pybind11::object {
             if (!pybind11::isinstance<HeapBufferPoolStats>(other)) {
               return pybind11::reinterpret_borrow<pybind11::object>(
                   Py_NotImplemented);
             }
             return pybind11::bool_(
                 self.stats == other.cast<const HeapBufferPoolStats&>().stats);
           })
      .def("__repr__", &HeapBufferPoolStats::Repr);

  const PooledHeapBufferAllocator::Options kDefaultPoolOptions{};
  pybind11::class_<HeapBufferPool, HeapBufferPoolPtr>(
      m, "HeapBufferPool",
      "Bounded, thread-safe pool for large 256-byte-aligned host-heap KVStore "
      "buffers with idle TTL eviction.\n\n"
      "Allocations outside [min_pooled_bytes, min(max_block_bytes, "
      "max_cached_bytes)] delegate directly to the host heap. Setting "
      "max_cached_bytes=0, max_block_bytes=0, idle_ttl=0.0, or "
      "min_pooled_bytes > min(max_block_bytes, max_cached_bytes) disables "
      "caching (bypassed=True) with zero background threads. Returned "
      "RawBuffer views safely outlive the pool. Active pools spawn one lazy "
      "eviction thread on first pooled allocation when idle_ttl is finite and "
      "are not fork-safe afterward.")
      .def(pybind11::init(&CreateHeapBufferPool), pybind11::kw_only(),
           pybind11::arg("max_cached_bytes") =
               pybind11::int_(kDefaultPoolOptions.max_cached_bytes),
           pybind11::arg("min_pooled_bytes") =
               pybind11::int_(kDefaultPoolOptions.min_pooled_bytes),
           pybind11::arg("max_block_bytes") =
               pybind11::int_(kDefaultPoolOptions.max_block_bytes),
           pybind11::arg("idle_ttl") = pybind11::float_(
               absl::ToDoubleSeconds(kDefaultPoolOptions.idle_ttl)))
      .def_property_readonly("max_cached_bytes",
                             &HeapBufferPool::max_cached_bytes)
      .def_property_readonly("min_pooled_bytes",
                             &HeapBufferPool::min_pooled_bytes)
      .def_property_readonly("max_block_bytes",
                             &HeapBufferPool::max_block_bytes)
      .def_property_readonly("idle_ttl", &HeapBufferPool::idle_ttl)
      .def("trim_idle", &HeapBufferPool::TrimIdle,
           pybind11::call_guard<pybind11::gil_scoped_release>(),
           "Evicts idle cached blocks whose age reached idle_ttl; returns "
           "freed bytes.")
      .def("trim_all", &HeapBufferPool::TrimAll,
           pybind11::call_guard<pybind11::gil_scoped_release>(),
           "Evicts all idle cached blocks immediately; returns freed bytes.")
      .def("stats", &HeapBufferPool::GetStats,
           pybind11::call_guard<pybind11::gil_scoped_release>(),
           "Returns a point-in-time HeapBufferPoolStats snapshot.")
      .def("__eq__",
           [](const HeapBufferPool& self,
              pybind11::handle other) -> pybind11::object {
             if (!pybind11::isinstance<HeapBufferPool>(other)) {
               return pybind11::reinterpret_borrow<pybind11::object>(
                   Py_NotImplemented);
             }
             return pybind11::bool_(
                 self.allocator().get() ==
                 other.cast<const HeapBufferPool&>().allocator().get());
           })
      .def("__hash__",
           [](const HeapBufferPool& self) -> Py_hash_t {
             const auto hashed = static_cast<Py_hash_t>(
                 std::hash<const void*>{}(self.allocator().get()));
             return hashed == -1 ? -2 : hashed;
           })
      .def("__repr__", &HeapBufferPool::Repr);

  m.def("get_default_heap_buffer_pool", &GetDefaultHeapBufferPool,
        "Returns a handle sharing the process-wide lazy default "
        "HeapBufferPool used by KeyValueStore raw reads and writes.");
  m.def("set_default_heap_buffer_pool", &SetDefaultHeapBufferPool,
        pybind11::arg("pool"),
        "Replaces the process-wide default HeapBufferPool used by "
        "KeyValueStore raw reads and writes when no per-store or per-call "
        "buffer_pool is provided. Pass HeapBufferPool(max_cached_bytes=0) to "
        "disable default pooling.");

  pybind11::enum_<TopicConfig::TopicQoS>(m, "TopicQoS")
      .value("HIGH_RELIABILITY", TopicConfig::TopicQoS::HighReliability)
      .value("SENSOR", TopicConfig::TopicQoS::Sensor)
      .export_values();

  pybind11::class_<TopicConfig>(m, "TopicConfig")
      .def(pybind11::init<>())
      .def_readwrite("topic_qos", &TopicConfig::topic_qos);

  pybind11::class_<LivelinessQuery>(m, "LivelinessQuery");

  pybind11::class_<
      GilAwarePubSub,
      std::unique_ptr<GilAwarePubSub, PyReleaseGilDeleter<GilAwarePubSub>>>
      pubsub_class(m, "PubSub");
  pubsub_class
      .def(pybind11::init<>(),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def(pybind11::init<std::string_view>(),
           pybind11::arg("participant_name"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def(pybind11::init<std::string_view, std::string_view>(),
           pybind11::arg("participant_name"), pybind11::arg("config"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def_static("destroy_session_when_unused",
                  &PubSub::DestroySessionWhenUnused,
                  pybind11::call_guard<pybind11::gil_scoped_release>())
      // Cast required for overloaded methods:
      // https://pybind11.readthedocs.io/en/stable/classes.html#overloaded-methods
      .def("create_publisher", &GilAwarePubSub::CreatePublisher,
           pybind11::arg("topic"), pybind11::arg("config") = TopicConfig{})
      .def("create_subscription", &CreateRawSubscription,
           pybind11::arg("topic"), pybind11::arg("config"),
           pybind11::arg("msg_callback") = nullptr)
      .def("create_subscription", &CreateSubscriptionWithConfig,
           pybind11::arg("topic"), pybind11::arg("config"),
           pybind11::arg("exemplar"), pybind11::arg("msg_callback") = nullptr,
           pybind11::arg("error_callback") = nullptr)
      .def("create_subscription", &CreateSubscription, pybind11::arg("topic"),
           pybind11::arg("exemplar"), pybind11::arg("msg_callback") = nullptr,
           pybind11::arg("error_callback") = nullptr)
      .def_property(
          "heap_buffer_pool", &GetPubSubHeapBufferPool,
          &SetPubSubHeapBufferPool,
          "Optional HeapBufferPool inherited by key_value_store() and "
          "replication_key_value_store() handles created from this PubSub "
          "instance (None falls back to the process-wide default pool).")
      .def("key_value_store", &CreateKeyValueStore,
           pybind11::arg("prefix_override") = std::nullopt, pybind11::kw_only(),
           pybind11::arg("buffer_pool") = nullptr)
      .def("replication_key_value_store", &CreateReplicationKVStore,
           pybind11::kw_only(), pybind11::arg("buffer_pool") = nullptr)
      .def("declare_liveliness_token", &DeclareLivelinessToken)
      .def("drop_liveliness_token", &DropLivelinessToken)
      .def("create_liveliness_subscription", &CreateLivelinessSubscription)
      .def("liveliness_get", &LivelinessGet, pybind11::arg("keyexpr"),
           pybind11::arg("callback"), pybind11::arg("on_done"))
      .def("liveliness_get_all_synchronous", &LivelinessGetAllSynchronous,
           pybind11::arg("keyexpr"));

  pybind11::class_<Publisher,
                   std::unique_ptr<Publisher, PyReleaseGilDeleter<Publisher>>>
      publisher_class(m, "Publisher");
  publisher_class
      .def("publish",
           static_cast<absl::Status (Publisher::*)(
               const google::protobuf::Message&) const>(&Publisher::Publish),
           pybind11::arg("message"))
      .def("topic_name", &Publisher::TopicName)
      .def("has_matching_subscribers", &Publisher::HasMatchingSubscribers);

  pybind11::class_<KVQuery>(m, "KVQuery");

  pybind11::class_<KeyValueStore::SetWithVerificationOptions> set_options(
      m, "SetWithVerificationOptions");

  pybind11::native_enum<
      KeyValueStore::SetWithVerificationOptions::VerificationMode>(
      set_options, "VerificationMode", "enum.Enum")
      .value("FIRST_REPLY", KeyValueStore::SetWithVerificationOptions::
                                VerificationMode::kFirstReply)
      .value("HIGH_CONSISTENCY", KeyValueStore::SetWithVerificationOptions::
                                     VerificationMode::kHighConsistency)
      .finalize();

  set_options.def(pybind11::init<>())
      .def_readwrite("mode", &KeyValueStore::SetWithVerificationOptions::mode)
      .def_property(
          "timeout",
          [](const KeyValueStore::SetWithVerificationOptions& opt) {
            return absl::ToDoubleSeconds(opt.timeout);
          },
          [](KeyValueStore::SetWithVerificationOptions& opt, double s) {
            opt.timeout = absl::Seconds(s);
          });

  // Release the GIL when destroying RawBuffer from Python so releasing large
  // ImmutableBuffer allocations (e.g., munmap or shared-memory teardown) does
  // not stall other Python threads.
  pybind11::class_<RawBuffer,
                   std::unique_ptr<RawBuffer, PyReleaseGilDeleter<RawBuffer>>>(
      m, "RawBuffer", pybind11::buffer_protocol(),
      "Read-only zero-copy PEP 3118 buffer backed by an ImmutableBuffer.")
      .def_buffer(&RawBuffer::BufferInfo)
      .def("__len__", &RawBuffer::size)
      .def("__bytes__", &RawBuffer::ToBytes)
      .def("tobytes", &RawBuffer::ToBytes);

  pybind11::class_<KeyValueStore, std::shared_ptr<KeyValueStore>> kvstore_class(
      m, "KeyValueStore");
  kvstore_class
      .def("set",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Any&,
               std::optional<bool>)>(&KeyValueStore::Set),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::arg("high_consistency"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Message&,
               std::optional<bool>)>(
               &KeyValueStore::Set<const google::protobuf::Message&>),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::arg("high_consistency"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Any&)>(
               &KeyValueStore::Set),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Message&)>(
               &KeyValueStore::Set<const google::protobuf::Message&>),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set_with_verification",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Any&,
               const KeyValueStore::SetWithVerificationOptions&)>(
               &KeyValueStore::SetWithVerification),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::arg("options") =
               KeyValueStore::SetWithVerificationOptions(),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set_with_verification",
           static_cast<absl::Status (KeyValueStore::*)(
               absl::string_view, const google::protobuf::Message&,
               const KeyValueStore::SetWithVerificationOptions&)>(
               &KeyValueStore::SetWithVerification<
                   const google::protobuf::Message&>),
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::arg("options") =
               KeyValueStore::SetWithVerificationOptions(),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("set_raw", &SetRaw, pybind11::arg("key"), pybind11::arg("value"),
           pybind11::kw_only(), pybind11::arg("buffer_pool") = nullptr)
      .def("set_raw_with_verification", &SetRawWithVerification,
           pybind11::arg("key"), pybind11::arg("value"),
           pybind11::arg("options") =
               KeyValueStore::SetWithVerificationOptions(),
           pybind11::kw_only(), pybind11::arg("buffer_pool") = nullptr)
      .def("get", &Get, pybind11::arg("key"), pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("get_raw", &GetRaw, pybind11::arg("key"),
           pybind11::arg("timeout") = 10.0, pybind11::kw_only(),
           pybind11::arg("buffer_pool") = nullptr)
      .def("get_raw_buffer", &GetRawBuffer, pybind11::arg("key"),
           pybind11::arg("timeout") = 10.0, pybind11::kw_only(),
           pybind11::arg("buffer_pool") = nullptr,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("get_all", &GetAll)
      .def("get_all_synchronous", &GetAllSynchronous, pybind11::arg("keyexpr"),
           pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("list_all_keys", &ListAllKeys, pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("list_all_global_keys", &ListAllGlobalKeys,
           pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("list_all_onprem_keys", &ListAllOnpremKeys,
           pybind11::arg("workcell_name"), pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("delete", &KeyValueStore::Delete, pybind11::arg("key"),
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("admin_cloud_copy", &AdminCloudCopy, pybind11::arg("source_key"),
           pybind11::arg("target_key"), pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("create_subscription", &CreateRawKVStoreSubscription,
           pybind11::arg("key_expression"), pybind11::arg("config"),
           pybind11::arg("value_callback") = nullptr,
           pybind11::arg("del_callback") = nullptr)
      .def("create_subscription", &CreateKVStoreSubscription,
           pybind11::arg("key_expression"), pybind11::arg("config"),
           pybind11::arg("exemplar"), pybind11::arg("value_callback") = nullptr,
           pybind11::arg("del_callback") = nullptr,
           pybind11::arg("err_callback") = nullptr)
      .def("get_workcell_replication_namespace",
           &GetWorkcellReplicationNamespace, pybind11::arg("timeout") = 10,
           pybind11::call_guard<pybind11::gil_scoped_release>())
      .def("get_global_replication_namespace",
           &KeyValueStore::GetGlobalReplicationNamespace)
      .def_static("make_key", &MakeKey);

  // The python GIL does not need to be locked during the entire destructor
  // of this class. Instead, the custom deleter provided during its
  // construction will acquire the GIL only during the deletion of the
  // SubscriptionData object, which holds the Python callback.
  pybind11::class_<Subscription,
                   std::unique_ptr<Subscription, PySubscriptionDeleter>>
      sub_class(m, "Subscription");
  sub_class.def("topic_name", &Subscription::TopicName)
      .def("unsubscribe", &Subscription::Unsubscribe,
           pybind11::call_guard<pybind11::gil_scoped_release>());

  // The python GIL does not need to be locked during the entire destructor
  // of this class. Instead, the custom deleter provided during its
  // construction will acquire the GIL only during the deletion of the
  // SubscriptionData object, which holds the Python callback.
  pybind11::class_<
      LivelinessSubscription,
      std::unique_ptr<LivelinessSubscription, PyLivelinessSubscriptionDeleter>>
      liveliness_sub_class(m, "LivelinessSubscription");
  liveliness_sub_class
      .def("key_expression", &LivelinessSubscription::KeyExpression)
      .def("unsubscribe", &LivelinessSubscription::Unsubscribe,
           pybind11::call_guard<pybind11::gil_scoped_release>());

  // Helper function for passing command line flags from Python code
  // to C++. Can be used in Python tests which start their own Zenoh routers,
  // and need to pass their URLs to C++ code.
  m.def("parse_command_line", &ParseCommandLine);
  m.def("imw_is_initialized", []() { return Zenoh().imw_is_initialized(); });

  // Deprecation wrappers for legacy CamelCase Python APIs.
  // We use `pybind11::exec` to dynamically wrap and bind legacy methods to
  // their new snake_case equivalents. This avoids duplicating `.def()` calls in
  // C++, keeping the binary smaller and ensuring default arguments are not
  // duplicated.
  //
  // TODO: Remove this block and the `_deprecate` helpers when the legacy
  // CamelCase signatures are fully obsoleted.
  pybind11::exec(R"(
import warnings
import functools

def _deprecate_enum(cls, old_name, new_name):
    # Enum members are aliased directly rather than wrapped: neither
    # pybind11::enum_ nor enum.Enum supports per-member descriptors, so no
    # DeprecationWarning is emitted. The alias avoids duplicating the value in
    # the C++ bindings.
    setattr(cls, old_name, getattr(cls, new_name))

def _deprecate(cls, old_name, new_name):
    target = getattr(cls, new_name)

    @functools.wraps(target)
    def deprecated_wrapper(*args, **kwargs):
        warnings.warn(
            f"{cls.__name__}.{old_name} is deprecated. Use {cls.__name__}.{new_name} instead.",
            DeprecationWarning,
            stacklevel=2,
        )
        return target(*args, **kwargs)

    deprecated_wrapper.__doc__ = f"Deprecated: Use `{new_name}` instead.\n\n" + (target.__doc__ or "")
    setattr(cls, old_name, deprecated_wrapper)

def _deprecate_static(cls, old_name, new_name):
    target = getattr(cls, new_name)

    @functools.wraps(target)
    def deprecated_wrapper(*args, **kwargs):
        warnings.warn(
            f"{cls.__name__}.{old_name} is deprecated. Use {cls.__name__}.{new_name} instead.",
            DeprecationWarning,
            stacklevel=2,
        )
        return target(*args, **kwargs)

    deprecated_wrapper.__doc__ = f"Deprecated: Use `{new_name}` instead.\n\n" + (target.__doc__ or "")
    setattr(cls, old_name, staticmethod(deprecated_wrapper))

_deprecate_enum(TopicQoS, "HighReliability", "HIGH_RELIABILITY")
_deprecate_enum(TopicQoS, "Sensor", "SENSOR")

_deprecate_enum(SetWithVerificationOptions.VerificationMode, "kFirstReply", "FIRST_REPLY")
_deprecate_enum(SetWithVerificationOptions.VerificationMode, "kHighConsistency", "HIGH_CONSISTENCY")

_deprecate_static(PubSub, "DestroySessionWhenUnused", "destroy_session_when_unused")
_deprecate(PubSub, "CreatePublisher", "create_publisher")
_deprecate(PubSub, "CreateSubscription", "create_subscription")
_deprecate(PubSub, "KeyValueStore", "key_value_store")
_deprecate(PubSub, "ReplicationKeyValueStore", "replication_key_value_store")
_deprecate(PubSub, "DeclareLivelinessToken", "declare_liveliness_token")
_deprecate(PubSub, "DropLivelinessToken", "drop_liveliness_token")
_deprecate(PubSub, "CreateLivelinessSubscription", "create_liveliness_subscription")
_deprecate(PubSub, "LivelinessGet", "liveliness_get")
_deprecate(PubSub, "LivelinessGetAllSynchronous", "liveliness_get_all_synchronous")

_deprecate(Publisher, "Publish", "publish")
_deprecate(Publisher, "TopicName", "topic_name")
_deprecate(Publisher, "HasMatchingSubscribers", "has_matching_subscribers")

_deprecate(KeyValueStore, "Set", "set")
_deprecate(KeyValueStore, "SetWithVerification", "set_with_verification")
_deprecate(KeyValueStore, "Get", "get")
_deprecate(KeyValueStore, "GetAll", "get_all")
_deprecate(KeyValueStore, "GetAllSynchronous", "get_all_synchronous")
_deprecate(KeyValueStore, "ListAllKeys", "list_all_keys")
_deprecate(KeyValueStore, "ListAllGlobalKeys", "list_all_global_keys")
_deprecate(KeyValueStore, "ListAllOnpremKeys", "list_all_onprem_keys")
_deprecate(KeyValueStore, "Delete", "delete")
_deprecate(KeyValueStore, "AdminCloudCopy", "admin_cloud_copy")
_deprecate(KeyValueStore, "CreateSubscription", "create_subscription")
_deprecate(KeyValueStore, "GetWorkcellReplicationNamespace", "get_workcell_replication_namespace")
_deprecate(KeyValueStore, "GetGlobalReplicationNamespace", "get_global_replication_namespace")
_deprecate_static(KeyValueStore, "MakeKey", "make_key")

_deprecate(Subscription, "TopicName", "topic_name")
_deprecate(Subscription, "Unsubscribe", "unsubscribe")

_deprecate(LivelinessSubscription, "KeyExpression", "key_expression")
_deprecate(LivelinessSubscription, "Unsubscribe", "unsubscribe")
)",
                 m.attr("__dict__"));
}

}  // namespace pubsub
}  // namespace intrinsic
