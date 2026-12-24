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

#ifndef INCODE_MIDDLEWARE_IMW_H_
#define INCODE_MIDDLEWARE_IMW_H_

#include <stddef.h>  // for size_t
#include <stdint.h>  // for uint64_t

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"

namespace intrinsic {

typedef enum imw_ret {
  IMW_OK = 0,
  IMW_ERROR = 1,
  IMW_NOT_INITIALIZED = 2,
  IMW_UNDEFINED = 3,
  IMW_ALREADY_EXISTS = 4,
} imw_ret_t;

typedef enum imw_encoding : int {
  // Legacy VarInt length-prefixed framing (`ze_serialize_buf`) with Zenoh's
  // default `zenoh/bytes` encoding. Used by `imw_publish`, `imw_set`,
  // `imw_query`, and `imw_queryable_reply`.
  IMW_ENCODING_VARINT_PREFIXED_BYTES = 0,
  // Unframed raw byte payload (`z_bytes_copy_from_buf` / `z_bytes_from_buf` /
  // `z_bytes_to_slice`) tagged with Zenoh's schema-qualified
  // `application/octet-stream;intrinsic.raw` encoding so untyped HTTP REST
  // `PUT` payloads (bare `application/octet-stream`) continue decoding as
  // `IMW_ENCODING_VARINT_PREFIXED_BYTES`.
  IMW_ENCODING_APPLICATION_OCTET_STREAM = 1,
  // Unframed serialized Protobuf payload tagged with Zenoh's
  // `application/protobuf` encoding.
  IMW_ENCODING_APPLICATION_PROTOBUF = 2,
  // Unrecognized incoming Zenoh MIME encoding (read-only metadata value;
  // rejected by write and reply APIs).
  IMW_ENCODING_UNKNOWN = 3,
} imw_encoding_t;

typedef enum imw_message_kind : int {
  IMW_MESSAGE_KIND_PUT = 0,
  IMW_MESSAGE_KIND_DELETE = 1,
} imw_message_kind_t;

struct imw_message_metadata_t {
  imw_message_kind_t kind = IMW_MESSAGE_KIND_PUT;
  imw_encoding_t encoding = IMW_ENCODING_VARINT_PREFIXED_BYTES;
};

typedef void imw_subscription_callback_fn(const char* keyexpr,
                                          const void* bytes,
                                          const size_t bytes_len,
                                          void* user_context);

typedef void imw_subscription_message_callback_fn(
    const char* keyexpr, const void* bytes, const size_t bytes_len,
    const imw_message_metadata_t* metadata, void* user_context);

typedef void imw_queryable_callback_fn(const char* keyexpr,
                                       const void* query_bytes,
                                       const size_t query_bytes_len,
                                       const void* query_context,
                                       void* user_context);

typedef void imw_liveliness_callback_fn(const char* keyexpr, bool alive,
                                        void* user_context);

typedef void imw_liveliness_get_callback_fn(const char* keyexpr,
                                            void* user_context);

typedef void imw_liveliness_get_on_done_callback_fn(const char* keyexpr,
                                                    void* user_context);

// This struct must be assignable, as it will be copied by assignment by
// imw_create_queryable() for later use.
struct imw_queryable_options_t {
  bool is_ros_service = false;
};

typedef void imw_query_callback_fn(const char* keyexpr,
                                   const void* response_bytes,
                                   const size_t response_bytes_len,
                                   void* user_context);

typedef void imw_query_message_callback_fn(
    const char* keyexpr, const void* response_bytes,
    const size_t response_bytes_len, const imw_message_metadata_t* metadata,
    void* user_context);

// Reads up to `dst_len` bytes from the current reply payload into `dst`,
// returning the number of bytes actually read (`0` at EOF or on invalid args).
// Only valid synchronously while the enclosing
// `imw_query_message_reader_callback_fn` invocation is active.
typedef size_t imw_payload_read_fn(void* reader_ctx, void* dst, size_t dst_len);

// Streaming reply callback for `imw_query_messages`. Receives `metadata` and
// exact `payload_len` before any intermediate Zenoh slice copy for unframed
// encodings; legacy `IMW_ENCODING_VARINT_PREFIXED_BYTES` replies are decoded
// first (undecodable replies are logged and skipped) unless `call_ros_service`
// is set (which streams raw wire bytes). This lets callers inspect `metadata`,
// allocate destination storage (for example, from a custom `BufferAllocator`),
// and pull payload bytes directly via `read_fn`.
//
// `read_fn` and `reader_ctx` are `nullptr` (with `payload_len == 0`) on
// `IMW_MESSAGE_KIND_DELETE` tombstones or when `skip_payload` is true.
typedef void imw_query_message_reader_callback_fn(
    const char* keyexpr, size_t payload_len, imw_payload_read_fn* read_fn,
    void* reader_ctx, const imw_message_metadata_t* metadata,
    void* user_context);

typedef void imw_query_on_done_callback_fn(const char* keyexpr,
                                           void* user_context);

typedef void imw_query_context_deleter_fn(void* user_context);

// This struct must be assignable, as it will be copied by assignment by
// imw_query() for later use.
struct imw_query_options_t {
  uint64_t timeout_ms = 0;
  bool call_ros_service = false;
  // Optional deleter invoked once after all reply callbacks and `on_done`
  // return (when the query's final internal reference drops), or before
  // returning on start failures (including IMW_NOT_INITIALIZED and invalid
  // arguments). Must be thread-safe; never runs concurrently with reply
  // callbacks or `on_done`.
  imw_query_context_deleter_fn* user_context_deleter = nullptr;
  // When true, skips decoding and copying reply payloads and delivers
  // `(nullptr, 0)` (or `(0, nullptr, nullptr)` for `message_reader_callback`)
  // while still populating `metadata` (encoding and message kind). Useful for
  // key listing and encoding-only verification polls.
  bool skip_payload = false;
  // Optional streaming reply callback for `imw_query_messages` (rejected with
  // `IMW_ERROR` on PUT-only `imw_query`). When non-null, `imw_zenoh` invokes
  // this callback instead of `imw_query_message_callback_fn` so callers can
  // read unframed reply payloads directly into caller-allocated storage without
  // an intermediate Zenoh slice copy; legacy
  // `IMW_ENCODING_VARINT_PREFIXED_BYTES` replies are decoded first (undecodable
  // replies are logged and skipped) unless `call_ros_service` is set (which
  // streams raw wire bytes).
  imw_query_message_reader_callback_fn* message_reader_callback = nullptr;
};

imw_ret_t imw_init(const char* config);
imw_ret_t imw_fini();
// Destroys the session immediately if no active init references or child
// entities (publishers, subscriptions, queryables) remain, or arms a sticky
// per-session latch to destroy the session as soon as both counts reach zero.
// Do not invoke session teardown (imw_fini / imw_destroy_session_when_unused)
// from inside an active Zenoh query reply callback.
imw_ret_t imw_destroy_session_when_unused();
bool imw_is_initialized();

// Returns true if IMW is initialized and shared memory is enabled in the
// active session's Zenoh config.
bool imw_is_shm_enabled();

// Opaque handle identifying a session-scoped SHM provider. Value 0 is reserved
// as an invalid sentinel.
using imw_shm_provider_id_t = uint64_t;
inline constexpr imw_shm_provider_id_t kImwInvalidShmProviderId = 0;
inline constexpr size_t kImwMinShmProviderAlignmentBytes = 256;
inline constexpr size_t kImwMaxShmProviderAlignmentBytes = 4096;

struct imw_shm_provider_options_t {
  // Total pool capacity in bytes (must be non-zero; rounded up to a multiple of
  // `alignment_bytes`).
  size_t pool_size_bytes = 0;
  // Power-of-two byte alignment in [256, 4096] bytes
  // (MutableBuffer::kAlignment up to portable page size).
  size_t alignment_bytes = kImwMinShmProviderAlignmentBytes;
};

// Creates a session-scoped POSIX SHM provider (requires SHM enabled in config)
// and returns a unique non-zero handle ID for it. Prefer `ShmBufferAllocator`
// for RAII provider lifetime outside IMW internals. Does not pin the session;
// session teardown destroys all active providers. Non-zero
// `options.pool_size_bytes` is rounded up to a multiple of
// `options.alignment_bytes` (default 256 bytes, MutableBuffer::kAlignment).
//
// Possible error status codes:
//   - absl::StatusCode::kFailedPrecondition: IMW is not initialized or session
//     is tearing down.
//   - absl::StatusCode::kUnimplemented: SHM is disabled in the session config.
//   - absl::StatusCode::kInvalidArgument: `options.pool_size_bytes` is zero or
//     overflows alignment, or `options.alignment_bytes` is not a power of two
//     in [256, 4096] bytes.
//   - absl::StatusCode::kInternal: Zenoh layout or POSIX SHM provider creation
//     failed.
absl::StatusOr<imw_shm_provider_id_t> imw_create_shm_provider(
    const imw_shm_provider_options_t& options);

// Destroys the SHM provider identified by `provider_id`.
//
// Possible status codes:
//   - absl::StatusCode::kOk: Provider destroyed.
//   - absl::StatusCode::kFailedPrecondition: IMW is not initialized or session
//     is tearing down.
//   - absl::StatusCode::kInvalidArgument: `provider_id` is
//     `kImwInvalidShmProviderId` (0).
//   - absl::StatusCode::kNotFound: No active provider exists with
//     `provider_id`.
absl::Status imw_destroy_shm_provider(imw_shm_provider_id_t provider_id);

// Allocates a mutable buffer of `size_bytes` from the SHM provider identified
// by `provider_id`. Non-zero allocations return a Zenoh SHM-backed
// `MutableBuffer` (`is_shm() == true`) aligned to the provider's configured
// `alignment_bytes`. Zero-byte allocations validate the session and provider
// ID, then return a valid empty host buffer (`is_shm() == false`) aligned to
// `MutableBuffer::kAlignment` (256 bytes). Returned `MutableBuffer`s (and
// `ImmutableBuffer`s frozen from them) are RAII-owned and release their SHM
// slot automatically when the last reference is destroyed (there is no
// separate free function); they safely outlive `imw_destroy_shm_provider()`
// and session teardown.
//
// Possible error status codes:
//   - absl::StatusCode::kFailedPrecondition: IMW is not initialized or session
//     is tearing down.
//   - absl::StatusCode::kInvalidArgument: `provider_id` is
//     `kImwInvalidShmProviderId` (0), `size_bytes` exceeds
//     `PTRDIFF_MAX - (alignment_bytes - 1)`, or `size_bytes` is rejected by
//     Zenoh's layout checks.
//   - absl::StatusCode::kNotFound: No active provider exists with
//     `provider_id`.
//   - absl::StatusCode::kResourceExhausted: Provider pool is out of memory or
//     fragmented after garbage collection and defragmentation.
//   - absl::StatusCode::kInternal: Unexpected Zenoh allocation or wrapping
//     failure.
absl::StatusOr<MutableBuffer> imw_allocate_shm_buffer(
    imw_shm_provider_id_t provider_id, size_t size_bytes);

imw_ret_t imw_create_publisher(const char* keyexpr, const char* qos);
imw_ret_t imw_destroy_publisher(const char* keyexpr);
imw_ret_t imw_publish(const char* keyexpr, const void* bytes,
                      const size_t bytes_len);
// Publishes `buffer` on an existing publisher for `keyexpr` without copying
// payload bytes (zero-copy Zenoh SHM for full-span SHM buffers, borrowed host
// bytes for host buffers and slices, empty payload for valid 0-byte buffers).
// `buffer` is not consumed and callers may drop or reuse it after return
// because the published payload retains its backing storage. `buffer.valid()`
// must be true (invalid or default-constructed buffers return `IMW_ERROR`).
// Published Zenoh SHM buffers remain backed by shared POSIX memory, so peers
// with write access to the SHM directory can mutate payload bytes after
// publish. Only unframed encodings (`IMW_ENCODING_APPLICATION_OCTET_STREAM`
// and `IMW_ENCODING_APPLICATION_PROTOBUF`) are accepted; legacy
// `IMW_ENCODING_VARINT_PREFIXED_BYTES` and read-only `IMW_ENCODING_UNKNOWN`
// return `IMW_ERROR`. Also returns `IMW_ERROR` for a null `keyexpr`, no
// existing publisher for `keyexpr`, or a failed Zenoh put, and
// `IMW_NOT_INITIALIZED` if IMW is not initialized.
imw_ret_t imw_publish_buffer(const char* keyexpr, const ImmutableBuffer& buffer,
                             imw_encoding_t encoding);
imw_ret_t imw_create_subscription(const char* keyexpr,
                                  imw_subscription_callback_fn* callback,
                                  const char* qos, void* user_context);
imw_ret_t imw_create_message_subscription(
    const char* keyexpr, imw_subscription_message_callback_fn* callback,
    const char* qos, void* user_context);
imw_ret_t imw_publisher_has_matching_subscribers(const char* keyexpr,
                                                 bool* has_matching);
imw_ret_t imw_destroy_subscription(const char* keyexpr,
                                   imw_subscription_callback_fn* callback,
                                   const void* user_context);
imw_ret_t imw_destroy_message_subscription(
    const char* keyexpr, imw_subscription_message_callback_fn* callback,
    const void* user_context);
int imw_keyexpr_includes(const char* left, const char* right);
int imw_keyexpr_intersects(const char* left, const char* right);
int imw_keyexpr_is_canon(const char* keyexpr);
imw_ret_t imw_create_queryable(const char* keyexpr,
                               imw_queryable_callback_fn* callback,
                               void* user_context,
                               imw_queryable_options_t* options);
imw_ret_t imw_destroy_queryable(const char* keyexpr,
                                imw_queryable_callback_fn* callback,
                                void* user_context);
// TODO(b/585305522): Once `ZenohHandle` function-pointer indirection
// (b/548680642) and the `IMW_ENCODING_APPLICATION_PROTOBUF` write cutover
// (b/585031754) complete, collapse `imw_set` and `imw_set_with_encoding` into
// one defaulted `imw_set` signature (and `imw_queryable_reply` and
// `imw_queryable_reply_with_encoding` into one defaulted
// `imw_queryable_reply`), while keeping PUT-only `imw_query` distinct
// from tombstone-delivering `imw_query_messages`.
imw_ret_t imw_queryable_reply(const void* query_context, const char* keyexpr,
                              const void* reply_bytes,
                              const size_t reply_bytes_len);
imw_ret_t imw_queryable_reply_with_encoding(const void* query_context,
                                            const char* keyexpr,
                                            const void* reply_bytes,
                                            const size_t reply_bytes_len,
                                            imw_encoding_t encoding);
imw_ret_t imw_query(const char* keyexpr, imw_query_callback_fn* callback,
                    imw_query_on_done_callback_fn* on_done,
                    const void* query_payload, const size_t query_payload_len,
                    void* user_context, imw_query_options_t* options);
imw_ret_t imw_query_messages(const char* keyexpr,
                             imw_query_message_callback_fn* callback,
                             imw_query_on_done_callback_fn* on_done,
                             const void* query_payload,
                             const size_t query_payload_len, void* user_context,
                             imw_query_options_t* options);
typedef void imw_payload_deleter_fn(void* data, void* context);

imw_ret_t imw_set(const char* keyexpr, const void* bytes,
                  const size_t bytes_len);
imw_ret_t imw_set_with_encoding(const char* keyexpr, const void* bytes,
                                const size_t bytes_len,
                                imw_encoding_t encoding);
// Sets a key using caller-owned storage transferred to the middleware. Always
// invokes `deleter(const_cast<void*>(bytes), deleter_context)` exactly once
// (if non-null) once the middleware finishes with the buffer, including on
// every error return path and when `bytes_len == 0` or
// `encoding == IMW_ENCODING_VARINT_PREFIXED_BYTES`. For non-empty non-default
// encodings, wraps `[bytes, bytes + bytes_len)` without copying
// (`z_bytes_from_buf`), so
// `deleter` must be thread-safe and the bytes must remain valid and immutable
// until `deleter` runs (the middleware never mutates `bytes`).
imw_ret_t imw_set_with_encoding_and_deleter(const char* keyexpr,
                                            const void* bytes,
                                            const size_t bytes_len,
                                            imw_encoding_t encoding,
                                            imw_payload_deleter_fn* deleter,
                                            void* deleter_context);
imw_ret_t imw_delete_keyexpr(const char* keyexpr);
imw_ret_t imw_create_liveliness_subscription(
    const char* keyexpr, imw_liveliness_callback_fn* callback,
    bool notify_about_existing_tokens, void* user_context);
// Must only be called after the corresponding
// imw_create_liveliness_subscription() call has returned, and must not be
// called from within that subscription's liveliness callback.
imw_ret_t imw_destroy_liveliness_subscription(
    const char* keyexpr, imw_liveliness_callback_fn* callback,
    const void* user_context);
imw_ret_t imw_declare_liveliness_token(const char* keyexpr);
imw_ret_t imw_drop_liveliness_token(const char* keyexpr);
imw_ret_t imw_liveliness_get(const char* keyexpr,
                             imw_liveliness_get_callback_fn* callback,
                             imw_liveliness_get_on_done_callback_fn* on_done,
                             void* user_context);
const char* const imw_version();

}  // namespace intrinsic

#endif  // INCODE_MIDDLEWARE_IMW_H_
