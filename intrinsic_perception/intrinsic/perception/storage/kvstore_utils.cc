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

#include "intrinsic/perception/storage/kvstore_utils.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/functional/function_ref.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_factory.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "intrinsic/perception/storage/kvstore_factory.h"
#include "intrinsic/perception/storage/kvstore_options.h"
#include "intrinsic/platform/pubsub/kvstore.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/time/deadline_timeout.h"

namespace intrinsic::perception {
namespace {

// Shared bounded retry window and exponential backoff schedule for waiting on
// Zenoh router convergence — both `DELETE` tombstone propagation before
// `kFirstReply`-verified writes and transient `NotFound` routing races in
// freshly opened sessions (b/577138515).
// LINT.IfChange(kvstore_not_found_retry)
constexpr absl::Duration kRetryWindow = absl::Seconds(2);
constexpr absl::Duration kRetryDelayMin = absl::Milliseconds(10);
constexpr absl::Duration kRetryDelayMax = absl::Milliseconds(250);
constexpr double kRetryDelayFactor = 2.0;
// LINT.ThenChange(//intrinsic_perception/intrinsic/perception/client/v1/python/_kvstore_utils.py:kvstore_not_found_retry)

constexpr absl::Duration kDeletePollTimeout = absl::Milliseconds(100);

absl::Status ValidateKeyValueStoreKey(absl::string_view key,
                                      absl::string_view field_name) {
  if (key.empty()) {
    return absl::InvalidArgumentError(absl::StrCat(field_name, " is empty."));
  }
  const bool has_control_char =
      std::any_of(key.begin(), key.end(), [](char ch) {
        const auto byte = static_cast<unsigned char>(ch);
        return byte < 0x20 || byte == 0x7f;
      });
  if (has_control_char ||
      key.find_first_of("*?$#[]") != absl::string_view::npos) {
    return absl::InvalidArgumentError(
        absl::StrCat(field_name, " is invalid: ", key));
  }
  // Rejects leading/trailing `/`, empty `//` segments, and `.` / `..` segments.
  for (absl::string_view remaining = key;;) {
    const size_t slash = remaining.find('/');
    const absl::string_view segment = remaining.substr(0, slash);
    if (segment.empty() || segment == "." || segment == "..") {
      return absl::InvalidArgumentError(
          absl::StrCat(field_name, " is invalid: ", key));
    }
    if (slash == absl::string_view::npos) {
      break;
    }
    remaining.remove_prefix(slash + 1);
  }
  return absl::OkStatus();
}

absl::Status ValidateKeyValueStoreName(absl::string_view store) {
  if (store.empty()) {
    return absl::OkStatus();
  }
  INTR_RETURN_IF_ERROR(
      ValidateKeyValueStoreKey(store, "storage_location.store"));
  const absl::string_view root = store.substr(0, store.find('/'));
  if (root == "in" || absl::StartsWith(root, "@") || root == "interipc_ps" ||
      root == "interipc_kv" || root == "kv_store_repl") {
    return absl::InvalidArgumentError(absl::StrCat(
        "storage_location.store must not target reserved Zenoh namespace "
        "('in', '@*', 'interipc_ps', 'interipc_kv', or 'kv_store_repl'): ",
        store));
  }
  return absl::OkStatus();
}

absl::Status ValidateRawWriteOptions(const KeyValueStoreWriteOptions& options,
                                     bool buffer_valid,
                                     absl::string_view buffer_type_name) {
  if (!options.storage_location.has_value()) {
    return absl::InvalidArgumentError(
        "KeyValueStoreWriteOptions::storage_location key must not be empty.");
  }
  INTR_RETURN_IF_ERROR(ValidateStorageLocation(*options.storage_location));
  if (!buffer_valid) {
    return absl::InvalidArgumentError(
        absl::StrCat("Cannot set an invalid ", buffer_type_name, "."));
  }
  if (options.timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(absl::StrCat(
        "Timed out before writing raw key: ", options.storage_location->key()));
  }
  return absl::OkStatus();
}

}  // namespace

namespace kvstore_utils_internal {

absl::Status RetryOnTransientKeyNotFound(
    absl::string_view key, absl::Time deadline,
    absl::FunctionRef<absl::Status(absl::Duration)> try_fetch) {
  const absl::Time retry_deadline =
      std::min(deadline, absl::Now() + kRetryWindow);
  absl::Duration delay = kRetryDelayMin;
  while (true) {
    const absl::Status status = try_fetch(ToTimeout(deadline));
    if (!absl::IsNotFound(status) || absl::Now() + delay > retry_deadline) {
      INTR_RETURN_IF_ERROR(status).EmitStackTrace()
          << "Failed to get key '" << key << "' from KeyValueStore.";
      return absl::OkStatus();
    }
    LOG(WARNING) << "Key '" << key
                 << "' not found in KeyValueStore yet, retrying in " << delay
                 << ".";
    absl::SleepFor(delay);
    delay = std::min(delay * kRetryDelayFactor, kRetryDelayMax);
  }
}

}  // namespace kvstore_utils_internal

absl::Status ValidateStorageLocation(
    const intrinsic_proto::kvstore::StorageLocation& location) {
  INTR_RETURN_IF_ERROR(
      ValidateKeyValueStoreKey(location.key(), "storage_location.key"));
  return ValidateKeyValueStoreName(location.store());
}

absl::StatusOr<absl_nonnull std::shared_ptr<KeyValueStore>>
ResolveKeyValueStore(absl::string_view store,
                     std::optional<KeyValueStoreFactoryRef> kvstore_factory) {
  INTR_RETURN_IF_ERROR(ValidateKeyValueStoreName(store));
  INTR_ASSIGN_OR_RETURN(std::shared_ptr<KeyValueStore> kvstore,
                        kvstore_factory.has_value()
                            ? (*kvstore_factory)(store)
                            : OpenDefaultKeyValueStore(store));
  if (kvstore == nullptr) {
    return absl::InternalError(
        "KeyValueStoreFactory returned a null KeyValueStore.");
  }
  return kvstore;
}

absl::Status DeleteKeyIfPresent(KeyValueStore& kvstore, absl::string_view key) {
  const absl::Status status = kvstore.Delete(key);
  if (absl::IsNotFound(status)) {
    return absl::OkStatus();
  }
  return status;
}

absl::StatusOr<int> WaitForKeyDeletion(
    absl::string_view key, absl::Time deadline,
    absl::FunctionRef<absl::Status(absl::Duration)> probe_get) {
  const absl::Time delete_deadline =
      std::min(deadline, absl::Now() + kRetryWindow);
  absl::Duration delay = kRetryDelayMin;
  for (int attempts = 1;; ++attempts) {
    const absl::Duration remaining = ToTimeout(delete_deadline);
    if (remaining <= absl::ZeroDuration()) {
      return absl::DeadlineExceededError(absl::StrCat(
          "Timed out waiting for key deletion to propagate: ", key));
    }
    const absl::Duration poll_timeout = std::min(kDeletePollTimeout, remaining);
    const absl::Status get_status = probe_get(poll_timeout);
    if (absl::IsNotFound(get_status)) {
      return attempts;
    }
    if (!get_status.ok() && !absl::IsDeadlineExceeded(get_status)) {
      return get_status;
    }
    if (absl::Now() + delay >= delete_deadline) {
      return absl::DeadlineExceededError(absl::StrCat(
          "Timed out waiting for key deletion to propagate: ", key));
    }
    absl::SleepFor(delay);
    delay = std::min(delay * kRetryDelayFactor, kRetryDelayMax);
  }
}

absl::StatusOr<ImmutableBuffer> GetRawBufferWithRetry(
    const intrinsic_proto::kvstore::StorageLocation& location,
    const KeyValueStoreReadOptions& options) {
  INTR_RETURN_IF_ERROR(ValidateStorageLocation(location));
  if (options.timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before reading raw key: ", location.key()));
  }
  const absl::Time deadline = ToDeadline(options.timeout);
  INTR_ASSIGN_OR_RETURN(
      std::shared_ptr<KeyValueStore> kvstore,
      ResolveKeyValueStore(location.store(), options.kvstore_factory));
  const BufferAllocator& allocator = options.buffer_allocator != nullptr
                                         ? *options.buffer_allocator
                                         : HeapBufferAllocator::Instance();
  return GetWithTransientKeyNotFoundRetry<ImmutableBuffer>(
      location.key(), deadline, [&](absl::Duration remaining_timeout) {
        return kvstore->GetRaw(location.key(), remaining_timeout, allocator);
      });
}

absl::Status SetRawBuffer(MutableBuffer buffer,
                          const KeyValueStoreWriteOptions& options) {
  INTR_RETURN_IF_ERROR(
      ValidateRawWriteOptions(options, buffer.valid(), "MutableBuffer"));
  INTR_ASSIGN_OR_RETURN(ImmutableBuffer frozen,
                        FreezeMutableBuffer(std::move(buffer)));
  return SetRawBuffer(std::move(frozen), options);
}

absl::Status SetRawBuffer(ImmutableBuffer buffer,
                          const KeyValueStoreWriteOptions& options) {
  INTR_RETURN_IF_ERROR(
      ValidateRawWriteOptions(options, buffer.valid(), "ImmutableBuffer"));
  const intrinsic_proto::kvstore::StorageLocation& location =
      *options.storage_location;
  const absl::Time deadline = ToDeadline(options.timeout);
  INTR_ASSIGN_OR_RETURN(
      std::shared_ptr<KeyValueStore> kvstore,
      ResolveKeyValueStore(location.store(), options.kvstore_factory));
  if (options.mode == KeyValueStoreWriteOptions::Mode::kOverwriteUnverified) {
    return kvstore->SetRaw(location.key(), std::move(buffer));
  }
  INTR_RETURN_IF_ERROR(DeleteKeyIfPresent(*kvstore, location.key()));
  INTR_RETURN_IF_ERROR(
      WaitForKeyDeletion(
          location.key(), deadline,
          [&](absl::Duration poll_timeout) {
            const absl::Status status =
                kvstore->GetRaw(location.key(), poll_timeout).status();
            // While asynchronous deletion of a stale Protobuf entry is still
            // propagating, `GetRaw` returns `InvalidArgumentError`; treat it as
            // still present so polling continues until `NotFound`.
            return absl::IsInvalidArgument(status) ? absl::OkStatus() : status;
          })
          .status());

  const absl::Duration remaining_timeout = ToTimeout(deadline);
  if (remaining_timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before writing raw key: ", location.key()));
  }
  const KeyValueStore::SetWithVerificationOptions set_options{
      .mode = KeyValueStore::SetWithVerificationOptions::VerificationMode::
          kFirstReply,
      .timeout = remaining_timeout,
  };
  return kvstore->SetRawWithVerification(location.key(), std::move(buffer),
                                         set_options);
}

}  // namespace intrinsic::perception
