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

#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh.h"

#include <pthread.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include "absl/base/no_destructor.h"
#include "absl/cleanup/cleanup.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/escaping.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_internal.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_data_callback_context.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_liveliness_get_context.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_liveliness_token.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_query_context.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_queryable_context.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_reply_context.h"
#include "intrinsic_sdk/intrinsic/middleware/zenoh/imw_zenoh_shm_buffer.h"
#include "nlohmann/json.hpp"

using json = nlohmann::json;
using std::string;

namespace intrinsic {

static constexpr char kImwZenohVersion[] = "2.1.3";
static constexpr absl::Duration kDefaultLivelinessGetTimeout =
    absl::Minutes(10);

namespace {

constexpr char kRawOctetStreamEncoding[] =
    "application/octet-stream;intrinsic.raw";

// Schema-qualifies raw unframed payloads
// (`application/octet-stream;intrinsic.raw`) because Zenoh's HTTP REST plugin
// stamps untyped `PUT` payloads from `CloudPubsubConfigManager` (LEB128
// VarInt-prefixed `Any` protos) with bare `application/octet-stream`.
const z_loaned_encoding_t* RawOctetStreamEncoding() {
  static const absl::NoDestructor<z_owned_encoding_t> kOwned([]() {
    z_owned_encoding_t enc;
    const z_result_t res = z_encoding_from_str(&enc, kRawOctetStreamEncoding);
    if (res != Z_OK) {
      LOG(FATAL) << "Failed to initialize Zenoh raw encoding: "
                 << static_cast<int>(res);
    }
    return enc;
  }());
  return z_loan(*kOwned);
}

bool IsValidEncoding(imw_encoding_t encoding) {
  switch (encoding) {
    case IMW_ENCODING_VARINT_PREFIXED_BYTES:
    case IMW_ENCODING_APPLICATION_OCTET_STREAM:
    case IMW_ENCODING_APPLICATION_PROTOBUF:
      return true;
    case IMW_ENCODING_UNKNOWN:
      return false;
  }
  return false;
}

bool IsUnframedBufferEncoding(imw_encoding_t encoding) {
  switch (encoding) {
    case IMW_ENCODING_APPLICATION_OCTET_STREAM:
    case IMW_ENCODING_APPLICATION_PROTOBUF:
      return true;
    case IMW_ENCODING_VARINT_PREFIXED_BYTES:
    case IMW_ENCODING_UNKNOWN:
      return false;
  }
  return false;
}

imw_ret_t AttachZenohEncoding(imw_encoding_t encoding,
                              z_owned_encoding_t* out_encoding,
                              bool* out_has_encoding) {
  switch (encoding) {
    case IMW_ENCODING_VARINT_PREFIXED_BYTES:
      *out_has_encoding = false;
      return IMW_OK;
    case IMW_ENCODING_APPLICATION_OCTET_STREAM:
      z_encoding_clone(out_encoding, RawOctetStreamEncoding());
      *out_has_encoding = true;
      return IMW_OK;
    case IMW_ENCODING_APPLICATION_PROTOBUF:
      z_encoding_clone(out_encoding, z_encoding_application_protobuf());
      *out_has_encoding = true;
      return IMW_OK;
    case IMW_ENCODING_UNKNOWN:
      LOG(ERROR) << "Cannot attach read-only IMW_ENCODING_UNKNOWN";
      return IMW_ERROR;
  }
  LOG(ERROR) << "Unknown imw_encoding_t constant: "
             << static_cast<int>(encoding);
  return IMW_ERROR;
}

imw_encoding_t FromZenohEncoding(const z_loaned_encoding_t* encoding) {
  if (encoding == nullptr) {
    return IMW_ENCODING_VARINT_PREFIXED_BYTES;
  }
  if (z_encoding_equals(encoding, RawOctetStreamEncoding())) {
    return IMW_ENCODING_APPLICATION_OCTET_STREAM;
  }
  if (z_encoding_equals(encoding, z_encoding_application_protobuf())) {
    return IMW_ENCODING_APPLICATION_PROTOBUF;
  }
  if (z_encoding_equals(encoding, z_encoding_zenoh_bytes()) ||
      z_encoding_equals(encoding, z_encoding_application_octet_stream())) {
    return IMW_ENCODING_VARINT_PREFIXED_BYTES;
  }
  return IMW_ENCODING_UNKNOWN;
}

imw_message_metadata_t ExtractMessageMetadata(const z_loaned_sample_t* sample) {
  imw_message_metadata_t metadata;
  metadata.kind = (z_sample_kind(sample) == Z_SAMPLE_KIND_DELETE)
                      ? IMW_MESSAGE_KIND_DELETE
                      : IMW_MESSAGE_KIND_PUT;
  metadata.encoding = FromZenohEncoding(z_sample_encoding(sample));
  return metadata;
}

bool SerializePayloadForEncoding(const void* bytes, const size_t bytes_len,
                                 const imw_encoding_t encoding,
                                 const bool raw_override,
                                 z_owned_bytes_t* out_payload) {
  if (bytes_len > 0 && bytes == nullptr) {
    LOG(ERROR) << "Payload pointer is null with non-zero length: " << bytes_len;
    return false;
  }
  if (raw_override || encoding != IMW_ENCODING_VARINT_PREFIXED_BYTES) {
    if (bytes_len == 0) {
      z_bytes_empty(out_payload);
      return true;
    }
    const z_result_t result = z_bytes_copy_from_buf(
        out_payload, static_cast<const uint8_t*>(bytes), bytes_len);
    if (result != Z_OK) {
      LOG(ERROR) << "z_bytes_copy_from_buf failed: "
                 << static_cast<int>(result);
      return false;
    }
    return true;
  }
  static constexpr uint8_t kEmptyByte = 0;
  const uint8_t* ptr =
      (bytes != nullptr) ? static_cast<const uint8_t*>(bytes) : &kEmptyByte;
  const z_result_t result = ze_serialize_buf(out_payload, ptr, bytes_len);
  if (result != Z_OK) {
    LOG(ERROR) << "ze_serialize_buf failed: " << static_cast<int>(result);
    return false;
  }
  return true;
}

struct SliceReadCursor {
  const uint8_t* data = nullptr;
  size_t remaining = 0;
};

size_t ReadZenohBytes(void* reader_ctx, void* dst, size_t dst_len) {
  if (reader_ctx == nullptr || dst == nullptr || dst_len == 0) {
    return 0;
  }
  return z_bytes_reader_read(static_cast<z_bytes_reader_t*>(reader_ctx),
                             static_cast<uint8_t*>(dst), dst_len);
}

size_t ReadSliceBytes(void* reader_ctx, void* dst, size_t dst_len) {
  if (reader_ctx == nullptr || dst == nullptr || dst_len == 0) {
    return 0;
  }
  auto* cursor = static_cast<SliceReadCursor*>(reader_ctx);
  const size_t n = std::min(dst_len, cursor->remaining);
  if (n > 0) {
    std::memcpy(dst, cursor->data, n);
    cursor->data += n;
    cursor->remaining -= n;
  }
  return n;
}

bool DecodeMessagePayload(const z_loaned_sample_t* sample,
                          const imw_encoding_t encoding,
                          const bool raw_override, z_owned_slice_t* out_slice) {
  const z_loaned_bytes_t* payload = z_sample_payload(sample);
  const z_result_t result =
      (raw_override || encoding != IMW_ENCODING_VARINT_PREFIXED_BYTES)
          ? z_bytes_to_slice(payload, out_slice)
          : ze_deserialize_slice(payload, out_slice);
  if (result != Z_OK) {
    LOG(ERROR) << "Unable to deserialize message payload ("
               << static_cast<int>(result) << ")";
    return false;
  }
  return true;
}

struct QueryReplyDispatch {
  imw_query_callback_fn* user_callback = nullptr;
  imw_query_message_callback_fn* message_callback = nullptr;
  imw_query_message_reader_callback_fn* message_reader_callback = nullptr;
  void* user_context = nullptr;
  bool raw_override = false;
  bool skip_payload = false;
};

void DeliverEmptyQueryReply(const char* reply_keyexpr,
                            const imw_message_metadata_t& metadata,
                            const QueryReplyDispatch& dispatch) {
  if (dispatch.message_reader_callback != nullptr) {
    dispatch.message_reader_callback(reply_keyexpr, 0, nullptr, nullptr,
                                     &metadata, dispatch.user_context);
  } else if (dispatch.message_callback != nullptr) {
    dispatch.message_callback(reply_keyexpr, nullptr, 0, &metadata,
                              dispatch.user_context);
  } else if (metadata.kind != IMW_MESSAGE_KIND_DELETE &&
             dispatch.user_callback != nullptr) {
    dispatch.user_callback(reply_keyexpr, nullptr, 0, dispatch.user_context);
  }
}

void DeliverReaderQueryReply(const char* reply_keyexpr,
                             const z_loaned_sample_t* sample,
                             const imw_message_metadata_t& metadata,
                             const QueryReplyDispatch& dispatch) {
  // Stream unframed payloads straight from Zenoh's `z_bytes_reader_t` into
  // caller-owned storage so large reads skip `z_bytes_to_slice` allocation.
  if (dispatch.raw_override ||
      metadata.encoding != IMW_ENCODING_VARINT_PREFIXED_BYTES) {
    const z_loaned_bytes_t* payload = z_sample_payload(sample);
    z_bytes_reader_t reader = z_bytes_get_reader(payload);
    dispatch.message_reader_callback(reply_keyexpr, z_bytes_len(payload),
                                     &ReadZenohBytes, &reader, &metadata,
                                     dispatch.user_context);
    return;
  }
  z_owned_slice_t slice;
  if (!DecodeMessagePayload(sample, metadata.encoding, dispatch.raw_override,
                            &slice)) {
    LOG(ERROR) << "Unable to deserialize reply slice for reply keyexpr "
               << reply_keyexpr;
    return;
  }
  SliceReadCursor cursor{
      .data = z_slice_data(z_loan(slice)),
      .remaining = z_slice_len(z_loan(slice)),
  };
  dispatch.message_reader_callback(reply_keyexpr, cursor.remaining,
                                   &ReadSliceBytes, &cursor, &metadata,
                                   dispatch.user_context);
  z_drop(z_move(slice));
}

bool ValidateSetArgs(const z_owned_session_t& session, const char* keyexpr,
                     imw_encoding_t encoding, z_view_keyexpr_t* out_keyexpr) {
  if (!z_internal_check(session)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::set";
    return false;
  }
  if (keyexpr == nullptr || !IsValidEncoding(encoding)) {
    LOG(ERROR) << "Invalid arguments for set";
    return false;
  }
  if (Z_OK != z_view_keyexpr_from_str(out_keyexpr, keyexpr)) {
    LOG(ERROR) << "Invalid keyexpr for set: " << keyexpr;
    return false;
  }
  return true;
}

imw_ret_t PutPayloadWithEncoding(const z_loaned_session_t* session,
                                 const z_loaned_keyexpr_t* view_keyexpr,
                                 z_owned_bytes_t* payload,
                                 imw_encoding_t encoding) {
  z_put_options_t opts;
  z_put_options_default(&opts);
  opts.reliability = Z_RELIABILITY_RELIABLE;
  opts.congestion_control = Z_CONGESTION_CONTROL_BLOCK;
  z_owned_encoding_t owned_encoding;
  bool has_encoding = false;
  if (AttachZenohEncoding(encoding, &owned_encoding, &has_encoding) != IMW_OK) {
    z_drop(z_move(*payload));
    return IMW_ERROR;
  }
  if (has_encoding) {
    opts.encoding = z_move(owned_encoding);
  }
  const int8_t result = z_put(session, view_keyexpr, z_move(*payload), &opts);
  return result == 0 ? IMW_OK : IMW_ERROR;
}

// Caps finite query timeouts at ~34.8 years (1ULL << 40 ms) before converting
// to signed int64_t / absl::Milliseconds so huge uint64_t values never wrap.
constexpr uint64_t kMaxFiniteQueryTimeoutMs = 1ULL << 40;

bool ValidateQueryArgs(const z_owned_session_t& session,
                       const IMWZenohQueryParams& params,
                       z_view_keyexpr_t* out_keyexpr) {
  if (!z_internal_check(session)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::query";
    return false;
  }
  // `message_reader_callback` delivers DELETE tombstones alongside PUT replies,
  // so it is restricted to `imw_query_messages` and rejected on PUT-only
  // `imw_query`.
  const bool has_callback =
      params.is_message_query
          ? (params.message_callback != nullptr ||
             params.options.message_reader_callback != nullptr)
          : (params.callback != nullptr &&
             params.options.message_reader_callback == nullptr);
  if (params.keyexpr == nullptr || !has_callback) {
    LOG(ERROR) << "Invalid arguments for query";
    return false;
  }
  if (Z_OK != z_view_keyexpr_from_str(out_keyexpr, params.keyexpr)) {
    LOG(ERROR) << "Invalid keyexpr for query: " << params.keyexpr;
    return false;
  }
  return true;
}

// Derive Zenoh's minimum power-of-two SHM provider alignment from
// MutableBuffer::kAlignment. Zenoh's POSIX Talc backend requires every
// requested allocation alignment to be <= the provider's alignment and
// automatically aligns all allocations to it while preserving exact length.
static_assert(std::has_single_bit(MutableBuffer::kAlignment),
              "MutableBuffer::kAlignment must be a power of two");
static_assert(IMWZenoh::kMinShmProviderAlignmentBytes ==
                  MutableBuffer::kAlignment,
              "Minimum SHM provider alignment must match "
              "MutableBuffer::kAlignment");
static_assert(std::has_single_bit(IMWZenoh::kMaxShmProviderAlignmentBytes),
              "Maximum SHM provider alignment must be a power of two");
static_assert(IMWZenoh::kMaxShmProviderAlignmentBytes >=
                  IMWZenoh::kMinShmProviderAlignmentBytes,
              "Maximum SHM provider alignment must be >= minimum alignment");
static_assert(std::numeric_limits<size_t>::digits <=
                  std::numeric_limits<uint8_t>::max(),
              "size_t bit width must fit in uint8_t alignment exponent");

struct AlignedShmProviderLayout {
  size_t pool_size_bytes = 0;
  size_t alignment_bytes = 0;
  uint8_t alignment_pow = 0;
};

std::string ToStdString(const z_loaned_string_t* str) {
  if (str == nullptr) {
    return std::string();
  }
  const char* data = z_string_data(str);
  const size_t len = z_string_len(str);
  if (data == nullptr || len == 0) {
    return std::string();
  }
  return std::string(data, len);
}

std::string GetZenohLastError() {
  z_view_string_t last_error;
  zc_get_last_error(&last_error);
  return ToStdString(z_loan(last_error));
}

std::string FormatShmFailureDiagnostics(size_t active_providers,
                                        size_t active_pool_bytes) {
  std::string diag;
  absl::StrAppendFormat(
      &diag, "active_providers=%zu active_pool_bytes=%zu B euid=%u egid=%u",
      active_providers, active_pool_bytes, static_cast<unsigned int>(geteuid()),
      static_cast<unsigned int>(getegid()));

  auto format_rlimit = [](rlim_t value) {
    return value == RLIM_INFINITY
               ? std::string("unlimited")
               : absl::StrCat(static_cast<uint64_t>(value), " B");
  };
  struct rlimit memlock_limit{};
  if (getrlimit(RLIMIT_MEMLOCK, &memlock_limit) == 0) {
    absl::StrAppendFormat(&diag, " rlimit_memlock=(soft=%s, hard=%s)",
                          format_rlimit(memlock_limit.rlim_cur),
                          format_rlimit(memlock_limit.rlim_max));
  } else {
    const int err = errno;
    absl::StrAppendFormat(&diag, " rlimit_memlock=error(%s)",
                          std::system_category().message(err));
  }

  // Matches zenoh-shm's shm_dir() lookup (zenoh_shm_path.patch), though
  // zenoh-shm latches ZENOH_SHM_PATH once per process via OnceLock.
  const char* env_shm_path = std::getenv("ZENOH_SHM_PATH");
  const char* shm_dir = (env_shm_path != nullptr && env_shm_path[0] != '\0')
                            ? env_shm_path
                            : "/dev/shm";
  struct stat st{};
  if (stat(shm_dir, &st) != 0) {
    const int err = errno;
    absl::StrAppendFormat(&diag, " env_shm_dir=%s(stat_error=%s)", shm_dir,
                          std::system_category().message(err));
    return diag;
  }

  absl::StrAppendFormat(&diag, " env_shm_dir=%s(mode=%04o owner=%u:%u", shm_dir,
                        static_cast<unsigned int>(st.st_mode & 07777),
                        static_cast<unsigned int>(st.st_uid),
                        static_cast<unsigned int>(st.st_gid));
  if (!S_ISDIR(st.st_mode)) {
    absl::StrAppend(&diag, " not_a_directory");
  }
  struct statvfs vfs{};
  if (statvfs(shm_dir, &vfs) == 0) {
    const uint64_t unit_bytes = vfs.f_frsize != 0 ? vfs.f_frsize : vfs.f_bsize;
    const uint64_t total_bytes =
        static_cast<uint64_t>(vfs.f_blocks) * unit_bytes;
    const uint64_t avail_bytes =
        static_cast<uint64_t>(vfs.f_bavail) * unit_bytes;
    absl::StrAppend(&diag, " avail=", avail_bytes, " B/", total_bytes, " B)");
  } else {
    const int err = errno;
    absl::StrAppendFormat(&diag, " statvfs_error=%s)",
                          std::system_category().message(err));
  }
  return diag;
}

absl::StatusOr<AlignedShmProviderLayout> ValidateAndAlignShmProviderOptions(
    const IMWZenoh::ShmProviderOptions& options) {
  if (!std::has_single_bit(options.alignment_bytes) ||
      options.alignment_bytes < MutableBuffer::kAlignment ||
      options.alignment_bytes > IMWZenoh::kMaxShmProviderAlignmentBytes) {
    return absl::InvalidArgumentError(
        absl::StrCat("SHM provider alignment must be a power of two in [",
                     MutableBuffer::kAlignment, ", ",
                     IMWZenoh::kMaxShmProviderAlignmentBytes, "] bytes (got ",
                     options.alignment_bytes, ")"));
  }
  if (options.pool_size_bytes == 0) {
    return absl::InvalidArgumentError("SHM pool size must be non-zero");
  }
  const size_t align_mask = options.alignment_bytes - 1;
  if (options.pool_size_bytes >
      std::numeric_limits<size_t>::max() - align_mask) {
    return absl::InvalidArgumentError(
        absl::StrCat("SHM pool size ", options.pool_size_bytes, " overflows ",
                     options.alignment_bytes, "-byte alignment"));
  }
  return AlignedShmProviderLayout{
      .pool_size_bytes = (options.pool_size_bytes + align_mask) & ~align_mask,
      .alignment_bytes = options.alignment_bytes,
      .alignment_pow =
          static_cast<uint8_t>(std::countr_zero(options.alignment_bytes)),
  };
}

// Process-wide monotonic ID generator so idle-session recreation cannot reuse
// a provider ID from a prior session (preventing cross-session ABA aliasing).
IMWZenoh::ShmProviderId NextShmProviderId() {
  static std::atomic<IMWZenoh::ShmProviderId> next_id{1};
  return next_id.fetch_add(1, std::memory_order_relaxed);
}

bool IsExhaustionAllocError(z_alloc_error_t alloc_error) {
  return alloc_error == Z_ALLOC_ERROR_OUT_OF_MEMORY ||
         alloc_error == Z_ALLOC_ERROR_NEED_DEFRAGMENT;
}

absl::StatusOr<std::string> ReadZenohConfigJson(
    const z_loaned_config_t* zenoh_config, const char* key) {
  if (zenoh_config == nullptr) {
    return absl::InvalidArgumentError("Zenoh config is null");
  }
  if (key == nullptr) {
    return absl::InvalidArgumentError("Zenoh config key is null");
  }
  z_owned_string_t value_str;
  const z_result_t res = zc_config_get_from_str(zenoh_config, key, &value_str);
  if (res == Z_EUNAVAILABLE) {
    return absl::NotFoundError(
        absl::StrCat("Missing ", key, " in Zenoh config"));
  }
  if (res != Z_OK) {
    return absl::InternalError(absl::StrCat(
        "Failed to read ", key,
        " from Zenoh config (z_result=", static_cast<int>(res), ")"));
  }
  absl::Cleanup drop = [&]() { z_drop(z_move(value_str)); };
  return ToStdString(z_loan(value_str));
}

absl::Duration ReadDefaultQueryTimeout(const z_loaned_config_t* zenoh_config) {
  const absl::StatusOr<std::string> raw =
      ReadZenohConfigJson(zenoh_config, "queries_default_timeout");
  uint64_t timeout_ms = 0;
  if (!raw.ok() || !absl::SimpleAtoi(*raw, &timeout_ms) || timeout_ms == 0) {
    return IMWZenoh::kDefaultQueryTimeout;
  }
  if (timeout_ms > kMaxFiniteQueryTimeoutMs) {
    return absl::InfiniteDuration();
  }
  return absl::Milliseconds(static_cast<int64_t>(timeout_ms));
}

absl::StatusOr<bool> ReadShmEnabled(const z_loaned_config_t* zenoh_config) {
  const absl::StatusOr<std::string> enabled =
      ReadZenohConfigJson(zenoh_config, Z_CONFIG_SHARED_MEMORY_KEY);
  if (!enabled.ok()) {
    return enabled.status();
  }
  if (*enabled == "true") {
    return true;
  }
  if (*enabled == "false") {
    return false;
  }
  return absl::InvalidArgumentError(absl::StrCat("Unexpected value for ",
                                                 Z_CONFIG_SHARED_MEMORY_KEY,
                                                 ": \"", *enabled, "\""));
}

// Computes the GC deadline on Abseil's wall clock to match
// `absl::CondVar::WaitWithDeadline`. A large forward NTP jump (> kQueryGcGrace)
// could reap a slow query early, which is bounded and safe under the contract.
absl::Time ComputeQueryGcDeadline(absl::Time now,
                                  const imw_query_options_t& options,
                                  absl::Duration default_timeout,
                                  absl::Duration gc_grace) {
  if (options.timeout_ms > kMaxFiniteQueryTimeoutMs) {
    return absl::InfiniteFuture();
  }
  const absl::Duration effective_timeout =
      options.timeout_ms == 0
          ? default_timeout
          : absl::Milliseconds(static_cast<int64_t>(options.timeout_ms));
  if (effective_timeout >= absl::InfiniteDuration()) {
    return absl::InfiniteFuture();
  }
  return now + effective_timeout + gc_grace;
}

bool BuildQueryPayload(const void* query_payload, size_t query_payload_len,
                       bool call_ros_service, z_owned_bytes_t* out_payload) {
  const z_result_t result =
      call_ros_service
          ? z_bytes_copy_from_buf(out_payload,
                                  static_cast<const uint8_t*>(query_payload),
                                  query_payload_len)
          : ze_serialize_buf(out_payload,
                             static_cast<const uint8_t*>(query_payload),
                             query_payload_len);
  if (result != Z_OK) {
    LOG(ERROR) << "Failed to build query payload: " << static_cast<int>(result);
    return false;
  }
  return true;
}

void BuildRosServiceAttachment(const z_id_t& zenoh_id,
                               z_owned_bytes_t* out_attachment) {
  // Matches rmw_zenoh_cpp/detail/attachment_helpers.cpp
  // AttachmentData::serialize_to_zbytes() layout for ROS 2 service calls.
  ze_owned_serializer_t serializer;
  ze_serializer_empty(&serializer);
  ze_serializer_serialize_str(z_loan_mut(serializer), "sequence_number");
  ze_serializer_serialize_int64(z_loan_mut(serializer), 0);  // placeholder
  ze_serializer_serialize_str(z_loan_mut(serializer), "source_timestamp");
  ze_serializer_serialize_int64(z_loan_mut(serializer), 0);  // placeholder
  ze_serializer_serialize_str(z_loan_mut(serializer), "source_gid");
  ze_serializer_serialize_buf(z_loan_mut(serializer), &zenoh_id.id[0],
                              sizeof(zenoh_id));
  ze_serializer_finish(z_move(serializer), out_attachment);
}

// Returns an escaped prefix (up to 256 bytes) of the reply error payload.
std::string ReplyErrorForLog(const z_loaned_reply_t* reply) {
  const z_loaned_reply_err_t* err = z_reply_err(reply);
  if (err == nullptr) {
    return "";
  }
  z_bytes_reader_t reader = z_bytes_get_reader(z_reply_err_payload(err));
  char buf[256];
  const size_t n = z_bytes_reader_read(&reader, reinterpret_cast<uint8_t*>(buf),
                                       sizeof(buf));
  return absl::CHexEscape(absl::string_view(buf, n));
}

}  // namespace

IMWZenoh::IMWZenoh() : active_queries_(IMWZenohQueryTable::Create()) {
  z_internal_session_null(&session_);
  memset(&zenoh_id_, 0, sizeof(zenoh_id_));
}

IMWZenoh::~IMWZenoh() {
  if (z_internal_check(session_)) {
    destroy_session();
  }
}

imw_ret_t IMWZenoh::create_session(const char* config) {
  if (z_internal_check(session_)) {
    return IMW_OK;
  }

  // We could create a default config here, but currently I think it's
  // better for users to supply an explicit config. Hopefully that will
  // lead to less confusion about what a "magic" default config is doing.
  if (!config) {
    LOG(ERROR) << "Zenoh config must not be NULL";
    return IMW_ERROR;
  }

  // First, extract IMW-specific config and create config without IMW
  // so that the Zenoh config parser doesn't complain about our extra keys
  std::string config_str(config);
  try {
    // the last parameter is to allow comments in the json
    json j_config = json::parse(config_str, nullptr, true, true);

    // if there is an "imw" key, let's parse it and then erase before
    // handing this JSON to Zenoh, since it will not tolerate "extra" data.
    if (j_config.contains("imw")) {
      configure_from_json(j_config["imw"]);
      j_config.erase("imw");
      config_str = j_config.dump();
    }
  } catch (json::parse_error& e) {
    LOG(ERROR) << "Unable to parse or use imw config. Is it proper JSON, "
                  "without JSON5 extensions? "
               << e.what();
  } catch (std::exception& e) {
    LOG(ERROR) << "Unknown other exception: " << e.what();
  }

  // Now, after removing the imw top-level key, we can pass the config to Zenoh
  z_owned_config_t zenoh_config;
  z_result_t result = zc_config_from_str(&zenoh_config, config_str.c_str());
  if (result < 0) {
    LOG(ERROR) << "Unable to create zenoh config (" << static_cast<int>(result)
               << ") from:\n"
               << config_str;
    return IMW_ERROR;
  }

  default_query_timeout_ = ReadDefaultQueryTimeout(z_loan(zenoh_config));
  const absl::StatusOr<bool> shm_enabled = ReadShmEnabled(z_loan(zenoh_config));

  result = z_open(&session_, z_move(zenoh_config), nullptr);
  if (result < 0) {
    LOG(ERROR) << "Unable to open Zenoh session";
    return IMW_ERROR;
  }

  active_queries_ = IMWZenohQueryTable::Create();
  if (introspection_enable_ && !introspection_init()) {
    // Tear down the partially opened session so a retried create_session()
    // starts fresh instead of returning IMW_OK on a half-initialized
    // instance.
    destroy_session();
    return IMW_ERROR;
  }

  if (!shm_enabled.ok() &&
      shm_enabled.status().code() != absl::StatusCode::kNotFound) {
    LOG(WARNING) << "Disabling SHM due to Zenoh config error: "
                 << shm_enabled.status();
  }
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    session_open_ = true;
    shm_enabled_ = shm_enabled.value_or(false);
  }

  return IMW_OK;
}

bool IMWZenoh::introspection_init() {
  zenoh_id_ = z_info_zid(z_loan(session_));

  // Store an ASCII version of the Zenoh ID so that we can include it in
  // introspection messages without doing this string-mashing every time
  // through the introspection-transmit loop. The Zenoh ID is 16 bytes
  // long, so this ASCII hex string will always have 32 chars.
  absl::string_view id_bytes((const char*)&zenoh_id_.id[0], 16);
  zenoh_id_str_ = absl::BytesToHexString(id_bytes);

  introspection_keyexpr_ =
      std::string("in/_introspection/sessions/") + zenoh_id_str_;
  if (create_publisher(introspection_keyexpr_.c_str(), "{}") != IMW_OK) {
    LOG(ERROR) << "Could not create introspection publisher!";
    return false;
  }

#ifdef __linux__
  // Read the command line used to invoke this process from /proc
  // so that we can send it along with the introspection messages,
  // for use in creating graphs of the system and other diagnostics
  FILE* cmdline_fd = fopen("/proc/self/cmdline", "r");
  if (cmdline_fd) {
    while (!feof(cmdline_fd)) {
      string token;
      while (true) {
        const int c = fgetc(cmdline_fd);
        if (c == 0 || c == EOF) break;
        token += static_cast<char>(c);
      }
      if (token.size() > 0) cmdline_.push_back(token);
      if (!introspection_transmit_process_args_)
        break;  // always transmit the process name, but args only on request
    }
    fclose(cmdline_fd);
  }
#endif

  // Save the PID so that we don't have to do a syscall every time
  // we send an introspection message, which includes the PID since
  // there are sometimes several copies of the same process image in
  // our clusters and it's nice to have a way to tell them apart.
  pid_ = static_cast<int>(getpid());

  // Because we are often running on Kubernetes pods, even the PID
  // is not totally unique; they are often very small single-digit
  // numbers if running in minimal containers. Let's send the hostname
  // as well, to help debugging. On Linux, HOST_NAME_MAX is 64 bytes.
  // We'll get and save the hostname here to avoid a syscall over and
  // over when sending introspection messages.
  char hostname_buf[HOST_NAME_MAX + 1] = {0};
  if (0 != gethostname(hostname_buf, sizeof(hostname_buf) - 1)) {
    LOG(ERROR) << "Error getting hostname";
    return false;
  }
  // We're guaranteed that there is a null char at the end, since the
  // zero-filled buffer is longer than HOST_NAME_MAX (64 chars).
  hostname_ = std::string(hostname_buf);

  introspection_thread_ =
      std::thread(&IMWZenoh::introspection_thread_func, this);
  {
    auto native_handle = introspection_thread_.native_handle();
    if (int errnum = pthread_setname_np(native_handle, "introspection");
        errnum != 0) {
      LOG(ERROR) << "Failed to set introspection thread name: "
                 << std::strerror(errnum);
    }
  }

  return true;
}

void IMWZenoh::configure_from_json(const json& j) {
  if (j.contains("introspection")) {
    const json& introspection_config = j["introspection"];
    if (introspection_config.contains("enable")) {
      introspection_enable_ = introspection_config["enable"].get<bool>();
    }
    if (introspection_config.contains("transmit_process_args")) {
      introspection_transmit_process_args_ =
          introspection_config["transmit_process_args"].get<bool>();
    }
    if (introspection_config.contains("transmit_interval")) {
      if (!absl::ParseDuration(
              introspection_config["transmit_interval"].get<string>(),
              &introspection_publish_interval_)) {
        LOG(WARNING) << "Unable to parse introspection interval. Using 1s";
      }
    }
  }
}

imw_ret_t IMWZenoh::destroy_session() {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::destroy_session";
    return IMW_ERROR;
  }

  {
    absl::MutexLock lock(&shm_provider_mutex_);
    session_open_ = false;
    shm_enabled_ = false;
  }

  // Let's be nice and close all our pending publishers and subscriptions
  {
    if (introspection_enable_ && introspection_thread_.joinable()) {
      // First, let's shut down introspection. This will mark the introspection
      // publisher for destruction, which we'll handle in the next block.
      // We must do this before locking the publishers mutex, so that the
      // introspection thread can finish its current work (if any) to exit.
      introspection_thread_exit_requested_.Notify();
      introspection_thread_.join();
    }

    absl::MutexLock lock(&publishers_mutex_);

    // In case we created publishers immediately before shutting down, we
    // may have some new publishers sitting in the new_publishers list.
    // Let's transfer them to the "normal" publishers list first before
    // wiping them all out.
    {
      absl::MutexLock lock(&new_publishers_mutex_);
      for (auto it = new_publishers_.begin(); it != new_publishers_.end();
           ++it) {
        publishers_.push_back(*it);
      }
      new_publishers_.clear();
    }

    for (auto it = publishers_.begin(); it != publishers_.end(); ++it) {
      (*it)->marked_for_deletion_.store(true);
    }
    destroy_publishers_marked_for_deletion();
  }

  {
    absl::MutexLock lock(&subscriptions_mutex_);
    for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ++it) {
      (*it)->clear_callbacks();
    }
  }
  destroy_empty_subscriptions();

  {
    std::list<std::shared_ptr<IMWZenohLivelinessSubscription>>
        subs_to_undeclare;
    {
      absl::MutexLock lock(&liveliness_subscriptions_mutex_);
      subs_to_undeclare.swap(liveliness_subscriptions_);
    }
    for (auto& sub : subs_to_undeclare) {
      sub->disable();
      z_undeclare_subscriber(z_move(sub->get_zenoh_sub()));
    }
  }

  {
    std::vector<std::unique_ptr<IMWZenohQueryable>> queryables_to_undeclare;
    {
      absl::MutexLock lock(&queryables_mutex_);
      for (auto it = queryables_.begin(); it != queryables_.end(); ++it) {
        queryables_to_undeclare.push_back(std::move(*it));
      }
      queryables_.clear();
    }
    for (auto& q : queryables_to_undeclare) {
      z_undeclare_queryable(z_move(q->get_zenoh_queryable()));
    }
  }

  {
    absl::MutexLock lock(&liveliness_tokens_mutex_);
    for (auto& [keyexpr, token] : liveliness_tokens_) {
      z_liveliness_token_drop(z_move(token->get_token()));
    }
    liveliness_tokens_.clear();
  }

  active_queries_->BeginShutdownAndJoinReaper();
  z_drop(z_move(session_));
  active_queries_->DrainRemaining();
  absl::flat_hash_map<ShmProviderId, std::shared_ptr<ShmProvider>>
      providers_to_destroy;
  {
    // Wait for any in-flight create_shm_provider() to observe
    // session_open_ == false and drop its uncommitted provider before
    // teardown completes.
    absl::MutexLock create_lock(&shm_provider_create_mutex_);
    absl::MutexLock lock(&shm_provider_mutex_);
    providers_to_destroy.swap(shm_providers_);
  }
  if (!providers_to_destroy.empty()) {
    const size_t released_count = providers_to_destroy.size();
    size_t released_pool_bytes = 0;
    for (const auto& [id, shm_provider] : providers_to_destroy) {
      released_pool_bytes += shm_provider->pool_size_bytes;
    }
    providers_to_destroy.clear();
    LOG(INFO) << "Released " << released_count
              << " Zenoh POSIX SHM provider(s) during session teardown "
                 "(total pool size "
              << released_pool_bytes << " bytes)";
  }
  return IMW_OK;
}

IMWZenoh::ShmProvider::ShmProvider() {
  z_internal_shm_provider_null(&provider);
}

IMWZenoh::ShmProvider::~ShmProvider() {
  if (z_internal_check(provider)) {
    z_drop(z_move(provider));
  }
}

bool IMWZenoh::is_shm_enabled() const {
  absl::MutexLock lock(&shm_provider_mutex_);
  return session_open_ && shm_enabled_;
}

absl::Status IMWZenoh::ValidateShmCreateLocked() const {
  if (!session_open_) {
    return absl::FailedPreconditionError(
        "Invalid session in IMWZenoh::create_shm_provider");
  }
  if (!shm_enabled_) {
    return absl::UnimplementedError(
        absl::StrCat("Cannot create SHM provider: ", Z_CONFIG_SHARED_MEMORY_KEY,
                     " is false in session Zenoh config"));
  }
  return absl::OkStatus();
}

absl::StatusOr<IMWZenoh::ShmProviderId> IMWZenoh::create_shm_provider(
    const ShmProviderOptions& options) {
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    if (absl::Status status = ValidateShmCreateLocked(); !status.ok()) {
      return status;
    }
  }

  const absl::StatusOr<AlignedShmProviderLayout> validated =
      ValidateAndAlignShmProviderOptions(options);
  if (!validated.ok()) {
    return validated.status();
  }

  absl::ReleasableMutexLock create_lock(&shm_provider_create_mutex_);
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    if (absl::Status status = ValidateShmCreateLocked(); !status.ok()) {
      return status;
    }
  }

  z_owned_memory_layout_t layout;
  z_internal_memory_layout_null(&layout);
  absl::Cleanup drop_layout = [&]() { z_drop(z_move(layout)); };
  const z_result_t layout_result =
      z_memory_layout_new(&layout, validated->pool_size_bytes,
                          z_alloc_alignment_t{validated->alignment_pow});
  if (layout_result != Z_OK || !z_internal_check(layout)) {
    const std::string zenoh_error =
        (layout_result != Z_OK) ? GetZenohLastError() : "";
    return absl::InternalError(
        absl::StrCat("Failed to create Zenoh SHM memory layout of ",
                     validated->pool_size_bytes,
                     " bytes (alignment=", validated->alignment_bytes,
                     ", z_result=", static_cast<int>(layout_result),
                     ", zenoh_error=\"", zenoh_error, "\")"));
  }

  auto shm_provider = std::make_shared<ShmProvider>();
  const z_result_t result = z_posix_shm_provider_with_layout_new(
      &shm_provider->provider, z_loan(layout));
  if (result != Z_OK || !z_internal_check(shm_provider->provider)) {
    const std::string zenoh_error = (result != Z_OK) ? GetZenohLastError() : "";
    shm_provider.reset();
    size_t active_providers = 0;
    size_t active_pool_bytes = 0;
    {
      absl::MutexLock lock(&shm_provider_mutex_);
      active_providers = shm_providers_.size();
      for (const auto& [id, active_entry] : shm_providers_) {
        active_pool_bytes += active_entry->pool_size_bytes;
      }
    }
    create_lock.Release();
    return absl::InternalError(absl::StrCat(
        "Failed to create Zenoh POSIX SHM provider of ",
        validated->pool_size_bytes, " bytes (alignment=",
        validated->alignment_bytes, ", z_result=", static_cast<int>(result),
        ", zenoh_error=\"", zenoh_error, "\", ",
        FormatShmFailureDiagnostics(active_providers, active_pool_bytes), ")"));
  }
  shm_provider->pool_size_bytes = validated->pool_size_bytes;
  shm_provider->alignment_bytes = validated->alignment_bytes;

  ShmProviderId provider_id = kInvalidShmProviderId;
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    if (absl::Status status = ValidateShmCreateLocked(); !status.ok()) {
      return status;
    }
    provider_id = NextShmProviderId();
    shm_providers_.emplace(provider_id, std::move(shm_provider));
  }

  LOG(INFO) << "Created Zenoh POSIX SHM provider " << provider_id
            << " with pool size " << validated->pool_size_bytes
            << " bytes (alignment " << validated->alignment_bytes << " bytes)";
  return provider_id;
}

absl::Status IMWZenoh::destroy_shm_provider(ShmProviderId provider_id) {
  std::shared_ptr<ShmProvider> provider_to_destroy;
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    if (!session_open_) {
      return absl::FailedPreconditionError(
          "Invalid session in IMWZenoh::destroy_shm_provider");
    }
    if (provider_id == kInvalidShmProviderId) {
      return absl::InvalidArgumentError("SHM provider ID must be non-zero");
    }
    auto it = shm_providers_.find(provider_id);
    if (it == shm_providers_.end()) {
      return absl::NotFoundError(
          absl::StrCat("No SHM provider exists with ID ", provider_id));
    }
    provider_to_destroy = std::move(it->second);
    shm_providers_.erase(it);
  }
  const size_t released_pool_size = provider_to_destroy->pool_size_bytes;
  provider_to_destroy.reset();
  LOG(INFO) << "Released Zenoh POSIX SHM provider " << provider_id
            << " (pool size " << released_pool_size << " bytes)";
  return absl::OkStatus();
}

absl::StatusOr<MutableBuffer> IMWZenoh::allocate_shm_buffer(
    ShmProviderId provider_id, size_t size_bytes) {
  std::shared_ptr<ShmProvider> shm_provider;
  {
    absl::MutexLock lock(&shm_provider_mutex_);
    if (!session_open_) {
      return absl::FailedPreconditionError(
          "Invalid session in IMWZenoh::allocate_shm_buffer");
    }
    if (provider_id == kInvalidShmProviderId) {
      return absl::InvalidArgumentError("SHM provider ID must be non-zero");
    }
    auto it = shm_providers_.find(provider_id);
    if (it == shm_providers_.end()) {
      return absl::NotFoundError(
          absl::StrCat("No SHM provider exists with ID ", provider_id));
    }
    shm_provider = it->second;
  }

  if (size_bytes == 0) {
    return HeapBufferAllocator::Instance().Allocate(0);
  }

  // Guard before entering Zenoh FFI: PosixShmProviderBackendTalc::layout_for()
  // rounds `size_bytes` up to `alignment_bytes` via AllocAlignment::align_size
  // (which panics on usize overflow) and passes the rounded size to Rust's
  // Layout::from_size_align_unchecked (which requires rounded_size <=
  // isize::MAX).
  const size_t align_mask = shm_provider->alignment_bytes - 1;
  if (size_bytes >
      static_cast<size_t>(std::numeric_limits<std::ptrdiff_t>::max()) -
          align_mask) {
    return absl::InvalidArgumentError(absl::StrCat(
        "SHM allocation size ", size_bytes, " exceeds maximum layout size for ",
        shm_provider->alignment_bytes, "-byte alignment"));
  }

  // Use the unaligned alloc API so Zenoh accepts arbitrary non-multiple
  // `size_bytes`; PosixShmProviderBackendTalc::layout_for() applies the
  // provider's configured `alignment_bytes` while preserving exact
  // `z_shm_mut_len() == size_bytes`.
  z_buf_layout_alloc_result_t result;
  z_shm_provider_alloc_gc_defrag(&result, z_loan(shm_provider->provider),
                                 size_bytes);
  if (result.status == ZC_BUF_LAYOUT_ALLOC_STATUS_ALLOC_ERROR &&
      IsExhaustionAllocError(result.alloc_error)) {
    // Work around zenoh-shm 1.8's GarbageCollect policy skipping its retry
    // when GC frees smaller chunks that coalesce into enough contiguous space
    // (`garbage_collect()` returns only the largest single freed chunk).
    z_shm_provider_alloc(&result, z_loan(shm_provider->provider), size_bytes);
  }
  switch (result.status) {
    case ZC_BUF_LAYOUT_ALLOC_STATUS_OK: {
      MutableBuffer buffer = WrapZenohShmMut(z_move(result.buf));
      if (!buffer.valid()) {
        return absl::InternalError(
            absl::StrCat("Failed to wrap Zenoh SHM chunk of ", size_bytes,
                         " bytes from provider ", provider_id,
                         " (alignment=", shm_provider->alignment_bytes, ")"));
      }
      return buffer;
    }
    case ZC_BUF_LAYOUT_ALLOC_STATUS_ALLOC_ERROR: {
      if (IsExhaustionAllocError(result.alloc_error)) {
        return absl::ResourceExhaustedError(absl::StrCat(
            "Zenoh SHM provider ", provider_id, " exhausted while allocating ",
            size_bytes, " bytes (pool_size=", shm_provider->pool_size_bytes,
            ", alignment=", shm_provider->alignment_bytes,
            ", alloc_error=", static_cast<int>(result.alloc_error), ")"));
      }
      return absl::InternalError(absl::StrCat(
          "Zenoh SHM provider ", provider_id, " failed to allocate ",
          size_bytes,
          " bytes (alloc_error=", static_cast<int>(result.alloc_error), ")"));
    }
    case ZC_BUF_LAYOUT_ALLOC_STATUS_LAYOUT_ERROR: {
      return absl::InvalidArgumentError(absl::StrCat(
          "Invalid Zenoh SHM allocation layout for ", size_bytes,
          " bytes on provider ", provider_id,
          " (alignment=", shm_provider->alignment_bytes,
          ", layout_error=", static_cast<int>(result.layout_error), ")"));
    }
  }
  return absl::InternalError(absl::StrCat(
      "Unexpected Zenoh SHM allocation status ",
      static_cast<int>(result.status), " for provider ", provider_id));
}

imw_ret_t IMWZenoh::create_publisher(const char* keyexpr, const char* qos) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::create_publisher";
    return IMW_ERROR;
  }

  z_owned_keyexpr_t zenoh_keyexpr;
  z_result_t result = z_keyexpr_from_str(&zenoh_keyexpr, keyexpr);
  if (result < 0) {
    LOG(ERROR) << "Unable to create publisher keyexpr ("
               << static_cast<int>(result) << ") from: " << keyexpr;
    return IMW_ERROR;
  }

  z_owned_publisher_t pub;
  result = z_declare_publisher(z_loan(session_), &pub, z_loan(zenoh_keyexpr),
                               nullptr);
  if (result < 0) {
    LOG(ERROR) << "z_declare_publisher failed: (" << static_cast<int>(result)
               << "): " << keyexpr;
    return IMW_ERROR;
  }
  absl::MutexLock lock(&new_publishers_mutex_);
  new_publishers_.emplace_back(
      std::make_shared<IMWZenohPublisher>(keyexpr, pub, zenoh_keyexpr));
  return IMW_OK;
}

imw_ret_t IMWZenoh::destroy_publisher(const char* keyexpr) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::destroy_publisher";
    return IMW_ERROR;
  }

  // to avoid a race with IMWZenoh::publish, instead of directly deleting
  // the publisher here, instead we will just mark it for deletion, and then
  // it will actually be deleted in the in IMWZenoh::publish()
  const string keyexpr_s(keyexpr);

  {
    absl::MutexLock lock(&publishers_mutex_);
    for (auto it = publishers_.begin(); it != publishers_.end(); ++it) {
      if ((*it)->get_keyexpr() != keyexpr_s) continue;
      if ((*it)->marked_for_deletion_.exchange(true)) continue;
      return IMW_OK;
    }

    absl::MutexLock new_lock(&new_publishers_mutex_);
    for (auto it = new_publishers_.begin(); it != new_publishers_.end(); ++it) {
      if ((*it)->get_keyexpr() != keyexpr_s) continue;
      if ((*it)->marked_for_deletion_.exchange(true)) continue;
      return IMW_OK;
    }
  }

  // If we get here, we didn't find a matching publisher. Print a sad message.
  LOG(ERROR) << "No publisher exists for keyexpr " << keyexpr;
  return IMW_ERROR;
}

std::shared_ptr<IMWZenohPublisher>
IMWZenoh::resolve_pending_publishers_and_get_matching(
    absl::string_view keyexpr) {
  // first add any new publishers, if any exist
  {
    absl::MutexLock lock(&new_publishers_mutex_);
    for (auto it = new_publishers_.begin(); it != new_publishers_.end(); ++it) {
      publishers_.push_back(*it);
    }
    new_publishers_.clear();
  }

  destroy_publishers_marked_for_deletion();

  // now see if we can find the publisher we actually wanted
  for (auto it = publishers_.begin(); it != publishers_.end(); ++it) {
    if ((*it)->get_keyexpr() != keyexpr) continue;
    if ((*it)->marked_for_deletion_.load()) continue;

    // If we get here, we're on the iterator for the requested publisher
    return *it;
  }

  return nullptr;
}

// If a Zenoh session subscribes and publishes the same topic, Zenoh
// will invoke the callbacks in a stack of publish-callback-publish-callback
// and so on. This makes it tricky to avoid deadlocking while also being
// safe for various orderings of create/destroy publishers and publish()
// calls overlapping from different threads. The strategy implemented here
// is to delay processing the destroy() calls until this function, when
// we can be sure they are not overlapping with calls to publish() from
// other threads, and if we just happen to be trying to publish() to
// a publisher that was just removed in a different thread's publish()
// call stack, it is OK because we are saving a shared_ptr to the publisher
// so that its refcount will not go to zero until we exit this function.
// Along similar lines, we only add new publishers in this function, to
// avoid having to lock the publishers mutex in the create_publisher()
// function, which could also find a way to cause a deadlock in the call
// stack.
imw_ret_t IMWZenoh::publish(const char* keyexpr, const void* bytes,
                            const size_t bytes_len) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::publish()";
    return IMW_ERROR;
  }

  std::shared_ptr<IMWZenohPublisher> publisher;
  {
    absl::MutexLock lock(&publishers_mutex_);
    publisher = resolve_pending_publishers_and_get_matching(keyexpr);
    if (publisher) {
      publisher->record_message_size(bytes_len);
    }
  }
  if (!publisher) {
    LOG(ERROR) << "No publisher exists for keyexpr " << keyexpr;
    return IMW_ERROR;
  }

  z_publisher_put_options_t options;
  z_publisher_put_options_default(&options);

  z_owned_bytes_t payload;
  ze_serialize_buf(&payload, static_cast<const uint8_t*>(bytes), bytes_len);
  z_publisher_put(z_loan(publisher->get_zenoh_pub()), z_move(payload),
                  &options);
  return IMW_OK;
}

imw_ret_t IMWZenoh::publish_buffer(const char* keyexpr,
                                   const ImmutableBuffer& buffer,
                                   imw_encoding_t encoding) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::publish_buffer()";
    return IMW_ERROR;
  }
  if (keyexpr == nullptr || !IsUnframedBufferEncoding(encoding)) {
    LOG(ERROR) << "Invalid arguments in IMWZenoh::publish_buffer()";
    return IMW_ERROR;
  }
  if (!buffer.valid()) {
    LOG(ERROR) << "Invalid buffer in IMWZenoh::publish_buffer()";
    return IMW_ERROR;
  }

  std::optional<buffer_internal::OwnedZenohBytes> payload =
      buffer_internal::PrivateAccessor::ToZenohBytes(buffer);
  if (!payload.has_value()) {
    LOG(ERROR) << "Failed to export buffer to Zenoh bytes in "
                  "IMWZenoh::publish_buffer()";
    return IMW_ERROR;
  }

  std::shared_ptr<IMWZenohPublisher> publisher;
  {
    absl::MutexLock lock(&publishers_mutex_);
    publisher = resolve_pending_publishers_and_get_matching(keyexpr);
    if (publisher) {
      // Match IMWZenoh::publish(): stats fields are non-atomic and guarded by
      // `publishers_mutex_`.
      publisher->record_message_size(buffer.size());
    }
  }
  if (!publisher) {
    LOG(ERROR) << "No publisher exists for keyexpr " << keyexpr;
    return IMW_ERROR;
  }

  z_publisher_put_options_t options;
  z_publisher_put_options_default(&options);
  z_owned_encoding_t owned_encoding;
  bool has_encoding = false;
  if (AttachZenohEncoding(encoding, &owned_encoding, &has_encoding) != IMW_OK) {
    return IMW_ERROR;
  }
  if (has_encoding) {
    options.encoding = z_move(owned_encoding);
  }

  const z_result_t result = z_publisher_put(z_loan(publisher->get_zenoh_pub()),
                                            payload->move(), &options);
  if (result != Z_OK) {
    LOG(ERROR) << "z_publisher_put failed (" << static_cast<int>(result)
               << ") for keyexpr " << keyexpr;
    return IMW_ERROR;
  }
  return IMW_OK;
}

imw_ret_t IMWZenoh::publisher_has_matching_subscribers(const char* keyexpr,
                                                       bool* has_matching) {
  if (!z_internal_check(session_)) {
    LOG(ERROR)
        << "Invalid session in IMWZenoh::publisher_has_matching_subscribers()";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);
  std::shared_ptr<IMWZenohPublisher> publisher;
  {
    absl::MutexLock lock(&publishers_mutex_);
    publisher = resolve_pending_publishers_and_get_matching(keyexpr);
  }
  if (!publisher) {
    LOG(ERROR) << "No publisher exists for keyexpr " << keyexpr;
    return IMW_ERROR;
  }

  z_matching_status_t matching_status;
  z_result_t result = z_publisher_get_matching_status(
      z_loan(publisher->get_zenoh_pub()), &matching_status);
  if (result < 0) {
    LOG(ERROR) << "Unable to get matching status for publisher with keyexpr "
               << keyexpr_s;
    return IMW_ERROR;
  }
  *has_matching = matching_status.matching;

  return IMW_OK;
}

imw_ret_t IMWZenoh::create_subscription_internal(
    const char* keyexpr, imw_subscription_callback_fn* legacy_callback,
    imw_subscription_message_callback_fn* message_callback, const char* qos,
    void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::create_subscription";
    return IMW_ERROR;
  }
  if (keyexpr == nullptr ||
      (legacy_callback == nullptr && message_callback == nullptr)) {
    LOG(ERROR) << "Invalid arguments in IMWZenoh::create_subscription";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);

  absl::MutexLock lock(&subscriptions_mutex_);

  // First iterate through our existing subscribers to see if this is a
  // repeat subscription that we should add to an existing subscription
  for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ++it) {
    if ((*it)->get_keyexpr() == keyexpr_s) {
      if (message_callback != nullptr) {
        (*it)->add_message_callback(message_callback, user_context);
      } else {
        (*it)->add_callback(legacy_callback, user_context);
      }
      return IMW_OK;
    }
  }

  z_view_keyexpr_t view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&view_keyexpr, keyexpr)) {
    LOG(ERROR) << "unable to create key expression from: " << keyexpr_s;
    return IMW_ERROR;
  }

  auto sub = (message_callback != nullptr)
                 ? std::make_shared<IMWZenohSubscription>(
                       keyexpr_s, message_callback, user_context)
                 : std::make_shared<IMWZenohSubscription>(
                       keyexpr_s, legacy_callback, user_context);

  z_owned_closure_sample_t closure;
  z_closure_sample(&closure, IMWZenoh::static_data_callback,
                   IMWZenoh::static_closure_drop,
                   new IMWZenohDataCallbackContext(sub));
  z_subscriber_options_t sub_opts;
  z_subscriber_options_default(&sub_opts);

  z_owned_subscriber_t zenoh_sub;
  z_result_t result =
      z_declare_subscriber(z_loan(session_), &zenoh_sub, z_loan(view_keyexpr),
                           z_move(closure), &sub_opts);

  if (result < 0) {
    LOG(ERROR) << "z_declare_subscriber failed for " << keyexpr_s;
    return IMW_ERROR;
  }

  sub->set_zenoh_sub(zenoh_sub);
  subscriptions_.push_back(std::move(sub));

  return IMW_OK;
}

imw_ret_t IMWZenoh::create_subscription(const char* keyexpr,
                                        imw_subscription_callback_fn* callback,
                                        const char* qos, void* user_context) {
  return create_subscription_internal(keyexpr, callback,
                                      /*message_callback=*/nullptr, qos,
                                      user_context);
}

imw_ret_t IMWZenoh::create_message_subscription(
    const char* keyexpr, imw_subscription_message_callback_fn* callback,
    const char* qos, void* user_context) {
  return create_subscription_internal(keyexpr, /*legacy_callback=*/nullptr,
                                      callback, qos, user_context);
}

imw_ret_t IMWZenoh::create_liveliness_subscription(
    const char* keyexpr, imw_liveliness_callback_fn* callback,
    bool notify_about_existing_tokens, void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::create_liveliness_subscription";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);

  z_view_keyexpr_t view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&view_keyexpr, keyexpr)) {
    LOG(ERROR) << "unable to create key expression from: " << keyexpr_s;
    return IMW_ERROR;
  }

  // Construct the subscription object before calling
  // z_liveliness_declare_subscriber() and without holding
  // liveliness_subscriptions_mutex_, because in Zenoh 1.10+ declaring a
  // liveliness subscriber with history=true synchronously invokes the callback
  // for existing local tokens before z_liveliness_declare_subscriber() returns.
  auto sub = std::make_shared<IMWZenohLivelinessSubscription>(
      keyexpr_s, callback, user_context);

  z_owned_closure_sample_t closure;
  z_closure_sample(&closure, IMWZenoh::static_liveliness_callback,
                   IMWZenoh::static_liveliness_closure_drop,
                   new LivelinessCallbackContext{sub});
  z_liveliness_subscriber_options_t sub_opts;
  z_liveliness_subscriber_options_default(&sub_opts);
  sub_opts.history = notify_about_existing_tokens;

  z_owned_subscriber_t zenoh_sub;
  z_result_t result = z_liveliness_declare_subscriber(
      z_loan(session_), &zenoh_sub, z_loan(view_keyexpr), z_move(closure),
      &sub_opts);

  if (result < 0) {
    LOG(ERROR) << "z_liveliness_declare_subscriber failed for " << keyexpr_s;
    return IMW_ERROR;
  }

  sub->set_zenoh_sub(zenoh_sub);
  {
    absl::MutexLock lock(&liveliness_subscriptions_mutex_);
    liveliness_subscriptions_.push_back(std::move(sub));
  }

  return IMW_OK;
}

imw_ret_t IMWZenoh::destroy_subscription_internal(
    const char* keyexpr, imw_subscription_callback_fn* legacy_callback,
    imw_subscription_message_callback_fn* message_callback,
    const void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::destroy_subscription";
    return IMW_ERROR;
  }
  if (keyexpr == nullptr ||
      (legacy_callback == nullptr && message_callback == nullptr)) {
    LOG(ERROR) << "Invalid arguments in IMWZenoh::destroy_subscription";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);
  std::shared_ptr<IMWZenohSubscription> sub;
  uint64_t detached_id = 0;
  bool needs_drain = false;
  bool undeclare = false;
  {
    absl::MutexLock lock(&subscriptions_mutex_);
    auto it = std::find_if(subscriptions_.begin(), subscriptions_.end(),
                           [&keyexpr_s](const auto& entry) {
                             return entry->get_keyexpr() == keyexpr_s;
                           });
    if (it == subscriptions_.end()) {
      LOG(ERROR) << "Could not find a subscription for " << keyexpr_s;
      return IMW_ERROR;
    }
    const bool removed =
        (message_callback != nullptr)
            ? (*it)->detach_message_callback(message_callback, user_context,
                                             &detached_id, &needs_drain)
            : (*it)->detach_callback(legacy_callback, user_context,
                                     &detached_id, &needs_drain);
    if (!removed) {
      LOG(ERROR) << "Could not remove callback for " << keyexpr_s;
      return IMW_ERROR;
    }
    sub = *it;
    if (sub->is_empty()) {
      undeclare = true;
      subscriptions_.erase(it);
    }
  }

  if (undeclare) {
    sub->wait_for_all_callbacks();
    z_undeclare_subscriber(z_move(sub->get_zenoh_sub()));
  } else if (needs_drain) {
    sub->wait_for_entry_drain(detached_id);
  }
  return IMW_OK;
}

imw_ret_t IMWZenoh::destroy_subscription(const char* keyexpr,
                                         imw_subscription_callback_fn* callback,
                                         const void* user_context) {
  return destroy_subscription_internal(keyexpr, callback,
                                       /*message_callback=*/nullptr,
                                       user_context);
}

imw_ret_t IMWZenoh::destroy_message_subscription(
    const char* keyexpr, imw_subscription_message_callback_fn* callback,
    const void* user_context) {
  return destroy_subscription_internal(keyexpr, /*legacy_callback=*/nullptr,
                                       callback, user_context);
}

imw_ret_t IMWZenoh::destroy_liveliness_subscription(
    const char* keyexpr, imw_liveliness_callback_fn* callback,
    const void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR)
        << "Invalid session in IMWZenoh::destroy_liveliness_subscription";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);
  std::shared_ptr<IMWZenohLivelinessSubscription> sub_to_undeclare;
  {
    absl::MutexLock lock(&liveliness_subscriptions_mutex_);
    for (auto it = liveliness_subscriptions_.begin();
         it != liveliness_subscriptions_.end(); ++it) {
      if ((*it)->get_keyexpr() == keyexpr_s &&
          (*it)->get_callback() == callback &&
          (*it)->get_user_context() == user_context) {
        sub_to_undeclare = std::move(*it);
        liveliness_subscriptions_.erase(it);
        break;
      }
    }
  }

  if (sub_to_undeclare != nullptr) {
    sub_to_undeclare->disable();
    z_undeclare_subscriber(z_move(sub_to_undeclare->get_zenoh_sub()));
    return IMW_OK;
  }

  // If we get here, that means we didn't find a matching subscriber. Bad.
  LOG(ERROR) << "Could not find a liveliness subscription for " << keyexpr_s;
  return IMW_ERROR;
}

void IMWZenoh::data_callback(IMWZenohSubscription& sub,
                             const z_loaned_sample_t* sample) {
  // Zenoh allows wildcards in subscription key expressions (`in/**`), so the
  // incoming sample's key expression (`in/FOO_42/BAR/BAZ`) can differ from the
  // registered subscription key expression. Pass the incoming sample's key
  // expression to the user callbacks on `sub`.
  z_view_string_t sample_keyexpr;
  z_keyexpr_as_view_string(z_sample_keyexpr(sample), &sample_keyexpr);
  const string sample_keyexpr_str(
      std::string_view(z_string_data(z_loan(sample_keyexpr)),
                       z_string_len(z_loan(sample_keyexpr))));

  const imw_message_metadata_t metadata = ExtractMessageMetadata(sample);
  if (metadata.kind == IMW_MESSAGE_KIND_DELETE) {
    sub.invoke_callbacks(sample_keyexpr_str.c_str(), nullptr, 0, metadata);
    return;
  }
  z_owned_slice_t slice;
  if (!DecodeMessagePayload(sample, metadata.encoding, /*raw_override=*/false,
                            &slice)) {
    LOG(ERROR) << "Unable to deserialize slice for sample_keyexpr "
               << sample_keyexpr_str;
    return;
  }
  sub.invoke_callbacks(sample_keyexpr_str.c_str(), z_slice_data(z_loan(slice)),
                       z_slice_len(z_loan(slice)), metadata);
  z_drop(z_move(slice));
}

void IMWZenoh::liveliness_get_callback(z_loaned_reply_t* reply,
                                       imw_liveliness_get_callback_fn* callback,
                                       void* untyped_context) {
  if (!z_reply_is_ok(reply)) {
    LOG(ERROR) << "IMWZenoh::liveliness_get_callback() received an error: "
               << ReplyErrorForLog(reply);
    return;
  }

  const z_loaned_sample_t* sample = z_reply_ok(reply);
  z_view_string_t reply_keyexpr;
  z_keyexpr_as_view_string(z_sample_keyexpr(sample), &reply_keyexpr);
  const std::string reply_keyexpr_str(
      std::string_view(z_string_data(z_loan(reply_keyexpr)),
                       z_string_len(z_loan(reply_keyexpr))));
  callback(reply_keyexpr_str.c_str(), untyped_context);
}

void IMWZenoh::destroy_publishers_marked_for_deletion() {
  // This function assumes that publishers_mutex_ is already locked!
  // remove any publishers marked for deletion
  for (auto it = publishers_.begin(); it != publishers_.end();) {
    if (!(*it)->marked_for_deletion_.load()) {
      ++it;
    } else if (it->use_count() > 1) {
      // Skip deletion if shared_ptr is held by others (e.g. in publish)
      ++it;
    } else {
      z_undeclare_publisher(z_move((*it)->get_zenoh_pub()));
      it = publishers_.erase(it);
    }
  }
}

void IMWZenoh::introspection_thread_func() {
  // todo(anyone): create a way to provide a human-readable name to pass
  // through the config JSON when creating this Zenoh session. A challenge is
  // that the IMWZenoh instance is shared between all usages in the same
  // process, so it probably makes sense to extract the process image name
  // and PID to use as the key name, rather than anything specific to the
  // instance of the IMWZenoh handler, so there isn't a race for who opens
  // it first and sets the name.

  // Maybe there is a better API to use for pacing a thread we can cancel, but
  // if we use a mutex like this, we can use AwaitWithDeadline() which seems
  // pretty great. This is from ToTW #111
  absl::Time next_publish_time(absl::Now() + introspection_publish_interval_);
  while (!introspection_thread_exit_requested_.WaitForNotificationWithDeadline(
      next_publish_time)) {
    introspection_collect_and_publish();
    next_publish_time += introspection_publish_interval_;

    // if we are behind schedule, skip forward as needed
    while (next_publish_time < absl::Now()) {
      next_publish_time += introspection_publish_interval_;
    }
  }

  destroy_publisher(introspection_keyexpr_.c_str());
}

// A single introspection cycle: collect and publish statistics
//
// This function is called periodically from introspection_thread_func()
void IMWZenoh::introspection_collect_and_publish() {
  timespec ts;
  if (clock_gettime(CLOCK_REALTIME, &ts)) {
    LOG(ERROR) << "clock_gettime failed!";
    return;
  }

  json json_time = {
      {"sec", ts.tv_sec},
      {"nsec", ts.tv_nsec},
  };
  json json_publishers;
  {
    // enter a scope for the publishers_mutex_ lock
    absl::MutexLock lock(&publishers_mutex_);
    for (auto it = publishers_.begin(); it != publishers_.end(); ++it) {
      // don't publish introspection statistics about introspection topics
      if ((*it)->get_keyexpr().rfind("in/_introspection/", 0) == 0) continue;

      json publisher_statistics = {
          {"name", (*it)->get_keyexpr()},
          {"messages", (*it)->get_n_messages()},
          {"bytes", (*it)->get_n_bytes()},
      };
      json_publishers.push_back(publisher_statistics);
    }
  }
  json json_subscriptions;
  std::vector<std::shared_ptr<IMWZenohSubscription>> subscriptions_copy;
  {
    absl::MutexLock lock(&subscriptions_mutex_);
    subscriptions_copy.assign(subscriptions_.begin(), subscriptions_.end());
  }
  for (const auto& sub : subscriptions_copy) {
    // don't publish introspection statistics about introspection topics
    if (sub->get_keyexpr().rfind("in/_introspection/", 0) == 0) continue;

    IMWZenohSubscription::Statistics s = sub->get_statistics();
    json json_subscription = {
        {"name", sub->get_keyexpr()},
        {"messages", s.n_messages},
        {"bytes", s.n_bytes},
    };
    json_subscriptions.push_back(json_subscription);
  }
  json json_introspection = {
      {"publishers", json_publishers},
      {"subscriptions", json_subscriptions},
      {"time", json_time},
      {"zenoh_id", zenoh_id_str_},
      {"command", cmdline_},
      {"pid", pid_},
      {"hostname", hostname_},
  };
  string s = json_introspection.dump(4);
  // We publish a null char in case anybody tries to parse the JSON
  // without appending their own null to avoid :boom:
  publish(introspection_keyexpr_.c_str(), s.c_str(), s.size() + 1);
}

int IMWZenoh::keyexpr_includes(const char* left, const char* right) {
  if (left == nullptr || right == nullptr) return -128;

  z_owned_keyexpr_t left_keyexpr;
  z_result_t result = z_keyexpr_from_str(&left_keyexpr, left);
  if (result < 0) return result;

  z_owned_keyexpr_t right_keyexpr;
  result = z_keyexpr_from_str(&right_keyexpr, right);
  if (result < 0) {
    z_keyexpr_drop(z_move(left_keyexpr));
    return result;
  }

  const bool includes =
      z_keyexpr_includes(z_loan(left_keyexpr), z_loan(right_keyexpr));

  z_keyexpr_drop(z_move(left_keyexpr));
  z_keyexpr_drop(z_move(right_keyexpr));

  return (includes ? 0 : 1);
}

int IMWZenoh::keyexpr_intersects(const char* left, const char* right) {
  if (left == nullptr || right == nullptr) return -128;

  z_owned_keyexpr_t left_keyexpr;
  z_owned_keyexpr_t right_keyexpr;

  z_result_t result = z_keyexpr_from_str(&left_keyexpr, left);
  if (result < 0) return result;

  result = z_keyexpr_from_str(&right_keyexpr, right);
  if (result < 0) {
    z_keyexpr_drop(z_move(left_keyexpr));
    return result;
  }

  const bool intersects =
      z_keyexpr_intersects(z_loan(left_keyexpr), z_loan(right_keyexpr));

  z_keyexpr_drop(z_move(left_keyexpr));
  z_keyexpr_drop(z_move(right_keyexpr));

  return (intersects ? 0 : 1);
}

int IMWZenoh::keyexpr_is_canon(const char* keyexpr) {
  if (!keyexpr) return -128;

  const int result =
      static_cast<int>(z_keyexpr_is_canon(keyexpr, strlen(keyexpr)));
  return result;
}

void IMWZenoh::query_callback(const char* keyexpr,
                              imw_query_callback_fn* user_callback,
                              imw_query_message_callback_fn* message_callback,
                              z_loaned_reply_t* reply, void* user_context,
                              const imw_query_options_t* options) {
  if (!z_reply_is_ok(reply)) {
    LOG(ERROR) << "IMWZenoh::query_callback() received an error in reply from: "
               << keyexpr << ": " << ReplyErrorForLog(reply);
    return;
  }
  const z_loaned_sample_t* sample = z_reply_ok(reply);
  z_view_string_t reply_keyexpr;
  z_keyexpr_as_view_string(z_sample_keyexpr(sample), &reply_keyexpr);
  const std::string reply_keyexpr_str(
      std::string_view(z_string_data(z_loan(reply_keyexpr)),
                       z_string_len(z_loan(reply_keyexpr))));
  const imw_message_metadata_t metadata = ExtractMessageMetadata(sample);
  const QueryReplyDispatch dispatch{
      .user_callback = user_callback,
      .message_callback = message_callback,
      .message_reader_callback =
          options != nullptr ? options->message_reader_callback : nullptr,
      .user_context = user_context,
      .raw_override = (options != nullptr) && options->call_ros_service,
      .skip_payload = (options != nullptr) && options->skip_payload,
  };
  if (metadata.kind == IMW_MESSAGE_KIND_DELETE || dispatch.skip_payload) {
    DeliverEmptyQueryReply(reply_keyexpr_str.c_str(), metadata, dispatch);
    return;
  }
  if (dispatch.message_reader_callback != nullptr) {
    DeliverReaderQueryReply(reply_keyexpr_str.c_str(), sample, metadata,
                            dispatch);
    return;
  }
  z_owned_slice_t slice;
  if (!DecodeMessagePayload(sample, metadata.encoding, dispatch.raw_override,
                            &slice)) {
    LOG(ERROR) << "Unable to deserialize reply slice for reply keyexpr "
               << reply_keyexpr_str;
    return;
  }
  if (dispatch.message_callback != nullptr) {
    dispatch.message_callback(
        reply_keyexpr_str.c_str(), z_slice_data(z_loan(slice)),
        z_slice_len(z_loan(slice)), &metadata, dispatch.user_context);
  } else if (dispatch.user_callback != nullptr) {
    dispatch.user_callback(reply_keyexpr_str.c_str(),
                           z_slice_data(z_loan(slice)),
                           z_slice_len(z_loan(slice)), dispatch.user_context);
  }
  z_drop(z_move(slice));
}

imw_ret_t IMWZenoh::query_internal(const IMWZenohQueryParams& params,
                                   const void* query_payload,
                                   const size_t query_payload_len) {
  absl::Cleanup delete_user_context = [&params]() {
    if (params.options.user_context_deleter != nullptr) {
      params.options.user_context_deleter(params.user_context);
    }
  };
  z_view_keyexpr_t view_keyexpr;
  if (!ValidateQueryArgs(session_, params, &view_keyexpr)) {
    return IMW_ERROR;
  }

  // NOTE: `payload` and `attachment` must remain at the same scope as `opts`
  // until `z_get()` consumes them, because `z_move()` passes ownership pointers
  // rather than relocating storage.
  z_owned_bytes_t payload;
  bool has_payload = false;
  if (query_payload != nullptr && query_payload_len > 0) {
    if (!BuildQueryPayload(query_payload, query_payload_len,
                           params.options.call_ros_service, &payload)) {
      return IMW_ERROR;
    }
    has_payload = true;
  }

  const absl::Time gc_deadline = ComputeQueryGcDeadline(
      absl::Now(), params.options, default_query_timeout_, query_gc_grace_);
  std::shared_ptr<IMWZenohQueryTable> query_table = active_queries_;
  std::shared_ptr<IMWZenohActiveQuery> active_query =
      query_table->Insert(params, gc_deadline);
  if (active_query == nullptr) {
    if (has_payload) {
      z_drop(z_move(payload));
    }
    LOG(ERROR) << "IMWZenoh query table is shutting down";
    return IMW_ERROR;
  }
  std::move(delete_user_context).Cancel();

  z_get_options_t opts;
  z_get_options_default(&opts);
  if (has_payload) {
    opts.payload = z_move(payload);
  }
  opts.timeout_ms = params.options.timeout_ms;
  opts.target = Z_QUERY_TARGET_ALL;
  opts.consolidation = z_query_consolidation_none();

  z_owned_bytes_t attachment;
  if (params.options.call_ros_service) {
    BuildRosServiceAttachment(zenoh_id_, &attachment);
    opts.attachment = z_move(attachment);
  }

  z_owned_closure_reply_t reply_closure;
  z_closure_reply(&reply_closure, static_query_callback, static_query_drop,
                  new IMWZenohQueryClosureContext{active_query, query_table,
                                                  active_query->id()});

  const z_result_t result = z_get(z_loan(session_), z_loan(view_keyexpr), "",
                                  z_move(reply_closure), &opts);
  if (result < 0) {
    LOG(ERROR) << "z_get() returned an error";
    query_table->Take(active_query->id());
    active_query->FinishZGet(/*z_get_ok=*/false);
    return IMW_ERROR;
  }
  active_query->FinishZGet(/*z_get_ok=*/true);
  return IMW_OK;
}

imw_ret_t IMWZenoh::query(const char* keyexpr, imw_query_callback_fn* callback,
                          imw_query_on_done_callback_fn* on_done,
                          const void* query_payload,
                          const size_t query_payload_len, void* user_context,
                          imw_query_options_t* options) {
  return query_internal(
      IMWZenohQueryParams{
          .keyexpr = keyexpr,
          .callback = callback,
          .message_callback = nullptr,
          .on_done = on_done,
          .user_context = user_context,
          .options = options != nullptr ? *options : imw_query_options_t{},
          .is_message_query = false,
      },
      query_payload, query_payload_len);
}

imw_ret_t IMWZenoh::query_messages(const char* keyexpr,
                                   imw_query_message_callback_fn* callback,
                                   imw_query_on_done_callback_fn* on_done,
                                   const void* query_payload,
                                   const size_t query_payload_len,
                                   void* user_context,
                                   imw_query_options_t* options) {
  return query_internal(
      IMWZenohQueryParams{
          .keyexpr = keyexpr,
          .callback = nullptr,
          .message_callback = callback,
          .on_done = on_done,
          .user_context = user_context,
          .options = options != nullptr ? *options : imw_query_options_t{},
          .is_message_query = true,
      },
      query_payload, query_payload_len);
}

imw_ret_t IMWZenoh::set(const char* keyexpr, const void* bytes,
                        const size_t bytes_len, imw_encoding_t encoding) {
  z_view_keyexpr_t view_keyexpr;
  if (!ValidateSetArgs(session_, keyexpr, encoding, &view_keyexpr)) {
    return IMW_ERROR;
  }

  z_owned_bytes_t payload;
  if (!SerializePayloadForEncoding(bytes, bytes_len, encoding,
                                   /*raw_override=*/false, &payload)) {
    return IMW_ERROR;
  }

  return PutPayloadWithEncoding(z_loan(session_), z_loan(view_keyexpr),
                                &payload, encoding);
}

imw_ret_t IMWZenoh::set_with_encoding_and_deleter(
    const char* keyexpr, const void* bytes, const size_t bytes_len,
    imw_encoding_t encoding, imw_payload_deleter_fn* deleter,
    void* deleter_context) {
  absl::Cleanup invoke_deleter = [&] {
    if (deleter != nullptr) {
      deleter(const_cast<void*>(bytes), deleter_context);
    }
  };

  z_view_keyexpr_t view_keyexpr;
  if (!ValidateSetArgs(session_, keyexpr, encoding, &view_keyexpr)) {
    return IMW_ERROR;
  }
  if (bytes_len > 0 && bytes == nullptr) {
    LOG(ERROR) << "Payload pointer is null with non-zero length: " << bytes_len;
    return IMW_ERROR;
  }

  z_owned_bytes_t payload;
  if (encoding == IMW_ENCODING_VARINT_PREFIXED_BYTES) {
    if (!SerializePayloadForEncoding(bytes, bytes_len, encoding,
                                     /*raw_override=*/false, &payload)) {
      return IMW_ERROR;
    }
    return PutPayloadWithEncoding(z_loan(session_), z_loan(view_keyexpr),
                                  &payload, encoding);
  }
  if (bytes_len == 0) {
    z_bytes_empty(&payload);
    return PutPayloadWithEncoding(z_loan(session_), z_loan(view_keyexpr),
                                  &payload, encoding);
  }

  const z_result_t result = z_bytes_from_buf(
      &payload, const_cast<uint8_t*>(static_cast<const uint8_t*>(bytes)),
      bytes_len, deleter, deleter_context);
  if (result != Z_OK) {
    LOG(ERROR) << "z_bytes_from_buf failed: " << static_cast<int>(result);
    return IMW_ERROR;
  }
  // Ownership of `bytes` and `deleter` now belongs to `payload`, which `z_put`
  // always consumes and drops on both success and failure.
  std::move(invoke_deleter).Cancel();
  return PutPayloadWithEncoding(z_loan(session_), z_loan(view_keyexpr),
                                &payload, encoding);
}

imw_ret_t IMWZenoh::delete_keyexpr(const char* keyexpr) {
  if (keyexpr == nullptr) {
    return IMW_ERROR;
  }

  z_view_keyexpr_t view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&view_keyexpr, keyexpr)) {
    LOG(ERROR) << "Invalid keyexpr for set: " << keyexpr;
    return IMW_ERROR;
  }

  z_result_t result = z_delete(z_loan(session_), z_loan(view_keyexpr), nullptr);
  return result == 0 ? IMW_OK : IMW_ERROR;
}

imw_ret_t IMWZenoh::create_queryable(const char* keyexpr,
                                     imw_queryable_callback_fn* callback,
                                     void* user_context,
                                     imw_queryable_options_t* options) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::create_queryable()";
    return IMW_ERROR;
  }

  const string keyexpr_s(keyexpr);

  z_view_keyexpr_t view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&view_keyexpr, keyexpr)) {
    LOG(ERROR) << "Invalid keyexpr for set: " << keyexpr;
    return IMW_ERROR;
  }

  z_owned_closure_query_t closure;
  z_closure_query(&closure, static_queryable_callback, static_queryable_drop,
                  new IMWZenohQueryableContext(this, keyexpr_s));

  z_owned_queryable_t queryable;
  const z_result_t result =
      z_declare_queryable(z_loan(session_), &queryable, z_loan(view_keyexpr),
                          z_move(closure), nullptr);
  if (result < 0) {
    LOG(ERROR) << "z_declare_queryable failed for " << keyexpr_s;
    return IMW_ERROR;
  }

  absl::MutexLock lock(&queryables_mutex_);
  queryables_.emplace_back(std::make_unique<IMWZenohQueryable>(
      keyexpr_s, callback, queryable, user_context, options));

  return IMW_OK;
}

void IMWZenoh::queryable_callback(const std::string& queryable_keyexpr,
                                  const z_loaned_query_t* query) {
  // This is a bit confusing, but since Zenoh allows wildcards in queryable
  // key expressions (keyexpr), it is possible that the keyexpr used to
  // create this queryable is different from the keyexpr of the query itself.
  z_view_string_t query_keyexpr_view_string;
  z_keyexpr_as_view_string(z_query_keyexpr(query), &query_keyexpr_view_string);

  const std::string query_keyexpr_str(
      std::string_view(z_string_data(z_loan(query_keyexpr_view_string)),
                       z_string_len(z_loan(query_keyexpr_view_string))));

  absl::MutexLock lock(&queryables_mutex_);

  for (auto it = queryables_.begin(); it != queryables_.end(); ++it) {
    if ((*it)->get_keyexpr() == queryable_keyexpr) {
      z_owned_slice_t slice;
      if (z_query_payload(query) != nullptr) {
        // Due to unfortunate historical reasons, payloads were originally
        // copied into and out of Zenoh using ze_serialize_buf() and
        // ze_deserialize_slice().  This works fine, but adds a VarInt field
        // (1-8 bytes, depending on the value) before the byte block begins.
        // The only penalty is the extra few bytes of that VarInt, so it was
        // left as-is to avoid potential incompatibility and regressions with
        // already-deployed services. However, when interoperating with
        // rmw_zenoh ROS services and clients, the rmw_zenoh side does not
        // insert (or remove) the VarInt at the beginning of the payload. As a
        // result, for deserialization to start on the correct byte, we must
        // not write the VarInt. This is, of course, what we meant to do
        // originally for intra-Flowstate transport, and will ideally switch to
        // at some point.  But for the time being, we stick with the
        // VarInt-prefixed serialization for intra-Flowstate, and use no prefix
        // for ROS rmw_zenoh interop, via the functions z_bytes_copy_from_buf()
        // and z_bytes_to_slice().
        if ((*it)->get_options().is_ros_service) {
          z_bytes_to_slice(z_query_payload(query), &slice);
        } else {
          ze_deserialize_slice(z_query_payload(query), &slice);
        }
      } else {
        z_slice_empty(&slice);
      }
      (*it)->invoke(query_keyexpr_str.c_str(), z_slice_data(z_loan(slice)),
                    z_slice_len(z_loan(slice)), query);
      z_drop(z_move(slice));
    }
  }
}

imw_ret_t IMWZenoh::destroy_queryable(const char* keyexpr,
                                      imw_queryable_callback_fn* callback,
                                      void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::destroy_queryable";
    return IMW_ERROR;
  }
  const string keyexpr_s(keyexpr);
  std::unique_ptr<IMWZenohQueryable> queryable_to_undeclare;
  {
    absl::MutexLock lock(&queryables_mutex_);
    for (auto it = queryables_.begin(); it != queryables_.end(); ++it) {
      if (((*it)->get_keyexpr() == keyexpr_s) &&
          ((*it)->get_callback() == callback) &&
          ((*it)->get_user_context() == user_context)) {
        queryable_to_undeclare = std::move(*it);
        queryables_.erase(it);
        break;
      }
    }
  }

  if (queryable_to_undeclare != nullptr) {
    z_undeclare_queryable(
        z_move(queryable_to_undeclare->get_zenoh_queryable()));
    return IMW_OK;
  }

  // If we get here, we didn't find a matching queryable.
  LOG(ERROR) << "Could not find a queryable for " << keyexpr_s;
  return IMW_ERROR;
}

imw_ret_t IMWZenoh::queryable_reply(const void* untyped_reply_context,
                                    const char* reply_keyexpr,
                                    const void* reply_bytes,
                                    const size_t reply_bytes_len,
                                    imw_encoding_t encoding) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::queryable_reply";
    return IMW_ERROR;
  }
  if (untyped_reply_context == nullptr || reply_keyexpr == nullptr ||
      !IsValidEncoding(encoding)) {
    LOG(ERROR) << "Invalid arguments in IMWZenoh::queryable_reply";
    return IMW_ERROR;
  }
  const IMWZenohReplyContext* reply_context =
      static_cast<const IMWZenohReplyContext*>(untyped_reply_context);
  if (reply_context->query_ == nullptr) {
    LOG(ERROR) << "Null query in IMWZenoh::queryable_reply";
    return IMW_ERROR;
  }

  z_view_keyexpr_t reply_view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&reply_view_keyexpr, reply_keyexpr)) {
    LOG(ERROR) << "unable to create key expression from: " << reply_keyexpr;
    return IMW_ERROR;
  }

  const bool raw_override = (reply_context->options_ != nullptr) &&
                            reply_context->options_->is_ros_service;
  z_owned_bytes_t reply_payload;
  if (!SerializePayloadForEncoding(reply_bytes, reply_bytes_len, encoding,
                                   raw_override, &reply_payload)) {
    return IMW_ERROR;
  }

  z_query_reply_options_t options;
  z_query_reply_options_default(&options);
  z_owned_encoding_t owned_encoding;
  bool has_encoding = false;
  if (AttachZenohEncoding(encoding, &owned_encoding, &has_encoding) != IMW_OK) {
    z_drop(z_move(reply_payload));
    return IMW_ERROR;
  }
  if (has_encoding) {
    options.encoding = z_move(owned_encoding);
  }

  const int8_t result =
      z_query_reply(reply_context->query_, z_loan(reply_view_keyexpr),
                    z_move(reply_payload), &options);

  return result == 0 ? IMW_OK : IMW_ERROR;
}

imw_ret_t IMWZenoh::declare_liveliness_token(const char* keyexpr) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::declare_liveliness_token";
    return IMW_ERROR;
  }

  std::string keyexpr_str(keyexpr);

  absl::MutexLock lock(&liveliness_tokens_mutex_);
  auto it = liveliness_tokens_.find(keyexpr_str);
  if (it != liveliness_tokens_.end()) {
    // Found existing token. Returning the "already exists" error.
    return IMW_ALREADY_EXISTS;
  }

  z_owned_keyexpr_t zenoh_keyexpr;
  z_result_t result = z_keyexpr_from_str(&zenoh_keyexpr, keyexpr);
  if (result < 0) {
    LOG(ERROR) << "Unable to create publisher keyexpr ("
               << static_cast<int>(result) << ") from: " << keyexpr;
    return IMW_ERROR;
  }

  z_liveliness_token_options_t opts;
  z_liveliness_token_options_default(&opts);

  z_owned_liveliness_token_t token;

  result = z_liveliness_declare_token(z_loan(session_), &token,
                                      z_loan(zenoh_keyexpr), &opts);
  if (result < 0) {
    LOG(ERROR) << "z_liveliness_declare_token failed: ("
               << static_cast<int>(result) << "): " << keyexpr;
    return IMW_ERROR;
  }

  liveliness_tokens_.emplace(keyexpr_str,
                             std::make_unique<IMWZenohLivelinessToken>(token));
  return IMW_OK;
}

imw_ret_t IMWZenoh::drop_liveliness_token(const char* keyexpr) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::declare_liveliness_token";
    return IMW_ERROR;
  }

  std::string keyexpr_str(keyexpr);

  absl::MutexLock lock(&liveliness_tokens_mutex_);
  auto it = liveliness_tokens_.find(keyexpr_str);
  if (it == liveliness_tokens_.end()) {
    LOG(WARNING) << "No liveliness tokens for " << keyexpr;
    return IMW_UNDEFINED;
  }

  // The token has zero references. Removing it.
  z_liveliness_token_drop(z_move(it->second->get_token()));
  liveliness_tokens_.erase(it);

  return IMW_OK;
}

imw_ret_t IMWZenoh::liveliness_get(
    const char* keyexpr, imw_liveliness_get_callback_fn* callback,
    imw_liveliness_get_on_done_callback_fn* on_done, void* user_context) {
  if (!z_internal_check(session_)) {
    LOG(ERROR) << "Invalid session in IMWZenoh::liveliness_get";
    return IMW_ERROR;
  }

  z_view_keyexpr_t view_keyexpr;
  if (Z_OK != z_view_keyexpr_from_str(&view_keyexpr, keyexpr)) {
    LOG(ERROR) << "Invalid keyexpr for liveliness_get: " << keyexpr;
    return IMW_ERROR;
  }

  z_owned_closure_reply_t reply_closure;
  z_closure_reply(&reply_closure, static_liveliness_get_callback,
                  static_liveliness_get_drop,
                  new IMWLivelinessGetContext(this, keyexpr, callback, on_done,
                                              user_context));
  z_liveliness_get_options_t opts;
  z_liveliness_get_options_default(&opts);
  opts.timeout_ms = absl::ToInt64Milliseconds(kDefaultLivelinessGetTimeout);

  const z_result_t result = z_liveliness_get(
      z_loan(session_), z_loan(view_keyexpr), z_move(reply_closure), &opts);
  if (result < 0) {
    LOG(ERROR) << "z_liveliness_get() returned an error";
    return IMW_ERROR;
  }
  return IMW_OK;
}

const char* const IMWZenoh::version() { return kImwZenohVersion; }

}  // namespace intrinsic
