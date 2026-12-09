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

#ifndef INTRINSIC_PERCEPTION_STORAGE_KVSTORE_UTILS_H_
#define INTRINSIC_PERCEPTION_STORAGE_KVSTORE_UTILS_H_

#include <memory>
#include <optional>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "intrinsic/perception/storage/kvstore_factory.h"
#include "intrinsic/perception/storage/kvstore_options.h"
#include "intrinsic/platform/pubsub/kvstore.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::perception {

namespace kvstore_utils_internal {

absl::Status RetryOnTransientKeyNotFound(
    absl::string_view key, absl::Time deadline,
    absl::FunctionRef<absl::Status(absl::Duration)> try_fetch);

}  // namespace kvstore_utils_internal

// Validates that `key` is a non-empty literal KeyValueStore key without leading
// or trailing `/`, empty `//` segments, `.` or `..` path segments, ASCII
// control characters (`< 0x20` or `0x7f`, including NUL), or Zenoh
// wildcard/selector characters (`*?$#[]`). Uses `field_name` in returned
// `InvalidArgumentError` messages.
absl::Status ValidateKeyValueStoreKey(
    absl::string_view key,
    absl::string_view field_name = "storage_location.key");

// Validates `location.key()` (via `ValidateKeyValueStoreKey`) and optional
// `location.store()`. An empty `store` is valid (selecting the default store);
// otherwise `store` must satisfy the same literal key rules and must not target
// reserved Zenoh/system root namespaces (`"in"`, any `"@"`-prefixed root,
// `"interipc_ps"`, `"interipc_kv"`, or `"kv_store_repl"`).
absl::Status ValidateStorageLocation(
    const intrinsic_proto::kvstore::StorageLocation& location);

// Resolves a non-null `KeyValueStore` for `store`, falling back to
// `OpenDefaultKeyValueStore()` when `kvstore_factory` is `std::nullopt`.
// When `store` is non-empty, validates it with `ValidateKeyValueStoreKey` and
// rejects reserved Zenoh/system root namespaces (`"in"`, any `"@"`-prefixed
// root, `"interipc_ps"`, `"interipc_kv"`, and `"kv_store_repl"`).
absl::StatusOr<absl_nonnull std::shared_ptr<KeyValueStore>>
ResolveKeyValueStore(absl::string_view store,
                     std::optional<KeyValueStoreFactoryRef> kvstore_factory);

// Deletes `key` from `kvstore`, treating `NotFound` as success.
absl::Status DeleteKeyIfPresent(KeyValueStore& kvstore, absl::string_view key);

// Polls `probe_get(poll_timeout)` with exponential backoff until it returns
// `NotFound`, bounded by a short deletion-propagation window and `deadline`, so
// a subsequent `kFirstReply` verification cannot match stale data. Returns the
// number of poll attempts performed.
absl::StatusOr<int> WaitForKeyDeletion(
    absl::string_view key, absl::Time deadline,
    absl::FunctionRef<absl::Status(absl::Duration)> probe_get);

// Retries `fetch_fn` on transient `NotFound` replies for `key` (Zenoh routing
// race in a freshly opened session, b/577138515) within a short bounded retry
// window capped by `deadline`, returning the fetched value on success.
template <typename T>
absl::StatusOr<T> GetWithTransientKeyNotFoundRetry(
    absl::string_view key, absl::Time deadline,
    absl::FunctionRef<absl::StatusOr<T>(absl::Duration)> fetch_fn) {
  std::optional<T> result;
  INTR_RETURN_IF_ERROR(kvstore_utils_internal::RetryOnTransientKeyNotFound(
      key, deadline, [&](absl::Duration remaining_timeout) -> absl::Status {
        absl::StatusOr<T> value = fetch_fn(remaining_timeout);
        if (!value.ok()) {
          return value.status();
        }
        result.emplace(*std::move(value));
        return absl::OkStatus();
      }));
  return *std::move(result);
}

// Fetches a raw byte buffer from `location` (validated via
// `ValidateStorageLocation`) in KeyValueStore, retrying transient `NotFound`
// replies within a short bounded window (capped by `options.timeout`). Uses
// `OpenDefaultKeyValueStore()` lazily when `options.kvstore_factory` is
// `std::nullopt`, and allocates from `*options.buffer_allocator` when non-null
// (defaulting to `HeapBufferAllocator::Instance()` when `nullptr`).
absl::StatusOr<ImmutableBuffer> GetRawBufferWithRetry(
    const intrinsic_proto::kvstore::StorageLocation& location,
    const KeyValueStoreReadOptions& options = {});

// Writes `buffer` (taking ownership unconditionally) to
// `*options.storage_location` (which must be populated and pass
// `ValidateStorageLocation`).
// - For `Mode::kDeleteAndVerify` (default), deletes any prior entry at
//   `*options.storage_location`, polls `WaitForKeyDeletion` until `NotFound`,
//   and writes via `SetRawWithVerification` (`kFirstReply`).
// - For `Mode::kOverwriteUnverified`, overwrites directly via `SetRaw` without
//   deleting, polling `WaitForKeyDeletion`, or verifying read-back.
// Uses `OpenDefaultKeyValueStore()` lazily when `options.kvstore_factory` is
// `std::nullopt`.
absl::Status SetRawBuffer(MutableBuffer buffer,
                          const KeyValueStoreWriteOptions& options);

// Overload accepting an already-frozen or adopted `ImmutableBuffer` by value
// without copying its payload bytes (pass `std::move(buffer)` to transfer
// ownership with zero atomic refcount overhead, or pass an lvalue to share
// ownership and keep the caller's handle valid).
absl::Status SetRawBuffer(ImmutableBuffer buffer,
                          const KeyValueStoreWriteOptions& options);

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_STORAGE_KVSTORE_UTILS_H_
