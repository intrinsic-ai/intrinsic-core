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

#ifndef INTRINSIC_PERCEPTION_STORAGE_CAPTURE_RESULT_STORAGE_H_
#define INTRINSIC_PERCEPTION_STORAGE_CAPTURE_RESULT_STORAGE_H_

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/proto/v1/capture_result.pb.h"
#include "intrinsic/perception/storage/kvstore_factory.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"

namespace intrinsic::perception {

// Retrieves only the v1 `CaptureResult` metadata proto from the given storage
// location without resolving any external `ImageBuffer.buffer_storage_location`
// payloads (any inline `ImageBuffer.data` is returned as-is). Transient
// `NotFound` errors are retried within a short bounded retry window capped by
// `timeout`.
absl::StatusOr<intrinsic_proto::perception::v1::CaptureResult>
GetCaptureResultProto(
    const intrinsic_proto::kvstore::StorageLocation& capture_result_location,
    KeyValueStoreFactoryRef kvstore_factory, absl::Duration timeout);

// Retrieves a capture result from the given storage location.
//
// External raw image buffer reads (and any shared-buffer copy fallback during
// `UnfreezeOrCopy`) allocate from `buffer_allocator` (defaulting to
// `HeapBufferAllocator::Instance()`). `buffer_allocator` is borrowed only for
// the duration of this call; the returned `CaptureResult` and its images safely
// outlive `buffer_allocator`.
absl::StatusOr<perception::CaptureResult> GetCaptureResult(
    const intrinsic_proto::kvstore::StorageLocation& capture_result_location,
    KeyValueStoreFactoryRef kvstore_factory, absl::Duration timeout,
    const BufferAllocator& buffer_allocator = HeapBufferAllocator::Instance());
// Disallow temporary allocators (for example `PooledHeapBufferAllocator()`) so
// callers cannot accidentally create and immediately destroy a stateful pool on
// every read, which would silently disable caching.
absl::StatusOr<perception::CaptureResult> GetCaptureResult(
    const intrinsic_proto::kvstore::StorageLocation& capture_result_location,
    KeyValueStoreFactoryRef kvstore_factory, absl::Duration timeout,
    const BufferAllocator&& buffer_allocator) = delete;

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_STORAGE_CAPTURE_RESULT_STORAGE_H_
