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

#ifndef INTRINSIC_PERCEPTION_STORAGE_KVSTORE_OPTIONS_H_
#define INTRINSIC_PERCEPTION_STORAGE_KVSTORE_OPTIONS_H_

#include <optional>

#include "absl/base/nullability.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic/perception/storage/kvstore_factory.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"

namespace intrinsic::perception {

// LINT.IfChange(default_kvstore_timeout)
inline constexpr absl::Duration kDefaultKeyValueStoreTimeout = absl::Seconds(5);
// LINT.ThenChange(//intrinsic_perception/intrinsic/perception/client/v1/python/_kvstore_utils.py:default_kvstore_timeout)

// Options controlling external buffer reads when converting protos
// (`FromProto`) that may carry `ImageBuffer::buffer_storage_location` instead
// of inline `data`.
struct KeyValueStoreReadOptions {
  // Optional non-owning factory for opening KeyValueStores. Because
  // `KeyValueStoreFactoryRef` is non-owning, the referenced callable must
  // outlive this options struct (prefer inline call-site initialization or a
  // named lvalue callable; do not bind a temporary to a named options
  // variable). When `std::nullopt`, a PubSub-backed factory is initialized
  // lazily only if an `ImageBuffer` uses `buffer_storage_location`.
  std::optional<KeyValueStoreFactoryRef> kvstore_factory;
  // Overall timeout for fetching external image buffers from KeyValueStore.
  absl::Duration timeout = kDefaultKeyValueStoreTimeout;
  // Optional non-owning allocator for raw external buffer reads (and any
  // shared-buffer copy fallback during `UnfreezeOrCopy`). Because this pointer
  // is non-owning, the referenced allocator must remain alive for the duration
  // of the read call; already-returned buffers and images safely outlive the
  // allocator. Taking the address of a temporary allocator is ill-formed in
  // C++. When `nullptr`, `HeapBufferAllocator::Instance()` is used.
  const BufferAllocator* absl_nullable buffer_allocator = nullptr;
};

// Options controlling external buffer writes when converting images to protos
// (`ToProto`). When `storage_location` is set, raw image buffer bytes are
// written to KeyValueStore and `ImageBuffer::buffer_storage_location` is
// populated instead of inline `data`.
struct KeyValueStoreWriteOptions {
  // Controls whether raw buffer writes delete prior entries and verify
  // propagation before returning.
  enum class Mode {
    // Deletes any prior entry (and `<base_key>/*` for `CaptureResult`), polls
    // `WaitForKeyDeletion` until `NotFound`, and writes via
    // `SetRawWithVerification` (`kFirstReply`). Default for standalone
    // `ToProto` callers.
    kDeleteAndVerify,
    // Writes target key(s) directly via `SetRaw` without upfront `Delete`,
    // deletion polling, or read-back verification. Intended for batch callers
    // (such as `EncodeAndStoreCaptureResultInKeyValueStore`) that write
    // disjoint sub-keys and subsequently commit a top-level metadata key via
    // `SetWithVerification` on the same `KeyValueStore` session.
    kOverwriteUnverified,
  };

  // Optional non-owning factory for opening KeyValueStores. Because
  // `KeyValueStoreFactoryRef` is non-owning, the referenced callable must
  // outlive this options struct (prefer inline call-site initialization or a
  // named lvalue callable; do not bind a temporary to a named options
  // variable). When `std::nullopt`, a PubSub-backed factory is initialized
  // lazily when `storage_location` is set.
  std::optional<KeyValueStoreFactoryRef> kvstore_factory;
  // Target storage location for external raw buffer storage (`std::nullopt`
  // keeps inline `ImageBuffer::data`).
  // - For single-image `ToProto` (`Image`, `SensorImage`), `key` is the exact
  //   KeyValueStore key for that buffer.
  // - For `CaptureResult` `ToProto`, `key` must contain only the base key
  //   prefix (`<base_key>`); each non-empty sensor buffer is written to
  //   `<base_key>/<sensor_id>`.
  std::optional<intrinsic_proto::kvstore::StorageLocation> storage_location;
  // Overall timeout for deleting stale keys and verifying raw buffer writes.
  absl::Duration timeout = kDefaultKeyValueStoreTimeout;
  // Deletion and propagation-verification mode for external raw buffer writes.
  Mode mode = Mode::kDeleteAndVerify;
};

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_STORAGE_KVSTORE_OPTIONS_H_
