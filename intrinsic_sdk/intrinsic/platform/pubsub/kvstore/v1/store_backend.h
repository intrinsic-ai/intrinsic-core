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

#ifndef INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_STORE_BACKEND_H_
#define INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_STORE_BACKEND_H_

#include <memory>
#include <string>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/any.pb.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic/platform/pubsub/kvstore/v1/kvstore.h"

namespace intrinsic::kvstore::v1::internal {

// Shared validation for `OpenOptions`, called by both `kv::Open()` and
// `FakeBackend::Open()`.
absl::Status ValidateOpenOptions(const OpenOptions& options);

// Internal handle owned by `kv::Subscription`. Implementations must be safe
// to call `Unsubscribe()` multiple times and from the destructor, must
// guarantee no further callback invocations after `Unsubscribe()` returns, and
// must tolerate callback destruction re-entering or destroying the owning
// object without touching `*this` after teardown starts.
class SubscriptionHandle {
 public:
  SubscriptionHandle(const SubscriptionHandle&) = delete;
  SubscriptionHandle& operator=(const SubscriptionHandle&) = delete;
  virtual ~SubscriptionHandle() = default;
  virtual void Unsubscribe() = 0;

 protected:
  SubscriptionHandle() = default;
};

// Internal polymorphic backend shared by the Zenoh façade (`kvstore.cc`) and
// `FakeBackend` (`fake_kvstore.cc`). All key/keyexpr validation and typed
// protobuf packing/unpacking happen in `kv::KeyValueStore` above this seam.
// Methods are named `*Any` (not `*Proto`) because `StoreBackend` carries packed
// `google::protobuf::Any` values, reserving `*Proto` for `kv::KeyValueStore`.
class StoreBackend {
 public:
  StoreBackend(const StoreBackend&) = delete;
  StoreBackend& operator=(const StoreBackend&) = delete;
  virtual ~StoreBackend() = default;

  virtual absl::string_view StorePrefix() const
      ABSL_ATTRIBUTE_LIFETIME_BOUND = 0;

  virtual absl::Status SetAny(absl::string_view key,
                              const google::protobuf::Any& value,
                              const SetOptions& options) const = 0;

  virtual absl::Status SetRaw(absl::string_view key, ImmutableBuffer value,
                              const SetOptions& options) const = 0;

  virtual absl::StatusOr<google::protobuf::Any> GetAny(
      absl::string_view key, const GetOptions& options) const = 0;

  virtual absl::StatusOr<ImmutableBuffer> GetRaw(
      absl::string_view key, const GetOptions& options,
      const BufferAllocator& allocator) const = 0;

  virtual absl::StatusOr<
      absl::flat_hash_map<std::string, google::protobuf::Any>>
  GetAllAny(absl::string_view keyexpr, const GetAllOptions& options) const = 0;

  virtual absl::StatusOr<absl::flat_hash_map<std::string, ImmutableBuffer>>
  GetAllRaw(absl::string_view keyexpr, const GetAllOptions& options) const = 0;

  virtual absl::StatusOr<std::vector<std::string>> ListKeys(
      absl::string_view keyexpr, const ListOptions& options) const = 0;

  virtual absl::Status Delete(absl::string_view key,
                              const DeleteOptions& options) const = 0;

  virtual absl::Status DeleteMatching(
      absl::string_view keyexpr,
      const DeleteMatchingOptions& options) const = 0;

  virtual absl::StatusOr<std::unique_ptr<SubscriptionHandle>> SubscribeAny(
      absl::string_view keyexpr, ValueCallback<google::protobuf::Any> callback,
      SubscriptionOptions options) const = 0;

  virtual absl::StatusOr<std::unique_ptr<SubscriptionHandle>> SubscribeRaw(
      absl::string_view keyexpr, RawValueCallback callback,
      SubscriptionOptions options) const = 0;

 protected:
  StoreBackend() = default;
};

}  // namespace intrinsic::kvstore::v1::internal

#endif  // INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_STORE_BACKEND_H_
