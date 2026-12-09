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

#include "intrinsic/perception/cameras/services/v1/camera_service_utils.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/cleanup/cleanup.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/cameras/image_source_interface.h"
#include "intrinsic/perception/cameras/sensor_image.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/encoding.h"
#include "intrinsic/perception/proto/v1/camera_config.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.pb.h"
#include "intrinsic/perception/proto/v1/capture_result.pb.h"
#include "intrinsic/perception/proto/v1/image_buffer.pb.h"
#include "intrinsic/perception/proto/v1/sensor_image.pb.h"
#include "intrinsic/perception/proto_conversion/v1/camera_config.h"
#include "intrinsic/perception/proto_conversion/v1/capture_result.h"
#include "intrinsic/perception/proto_conversion/v1/post_processing.h"
#include "intrinsic/perception/storage/kvstore_factory.h"
#include "intrinsic/perception/storage/kvstore_options.h"
#include "intrinsic/perception/storage/kvstore_utils.h"
#include "intrinsic/platform/pubsub/kvstore.h"
#include "intrinsic/platform/pubsub/publisher.h"
#include "intrinsic/platform/pubsub/pubsub.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"
#include "intrinsic/platform/pubsub/topic_config.h"
#include "intrinsic/stats/scoped_span.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/time/deadline_timeout.h"
#include "intrinsic/util/unique_id.h"

namespace intrinsic::perception {

namespace {

absl::Status PublishCaptureResult(
    const Publisher& publisher, const CaptureResult& capture,
    const EncodingBySensorId& encoding_by_sensor_id = {}) {
  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::perception::v1::CaptureResult capture_result_proto,
      intrinsic_proto::perception::v1::ToProto(capture, encoding_by_sensor_id),
      _.LogError());

  LOG_EVERY_N_SEC(INFO, 10)
      << "Publishing images on topic: " << publisher.TopicName();
  if (const absl::Status status =
          publisher.Publish(capture_result_proto, capture.capture_at);
      !status.ok()) {
    LOG(WARNING) << "Failed to publish image on topic: "
                 << publisher.TopicName() << " with error: " << status;
  }

  return absl::OkStatus();
}

absl::flat_hash_set<std::string> CollectSeparateBufferKeys(
    const intrinsic_proto::perception::v1::CaptureResult& proto,
    absl::string_view store, absl::string_view base_key) {
  auto normalize_store = [](absl::string_view name) {
    return name.empty() ? absl::string_view(kDefaultKeyPrefix) : name;
  };
  const absl::string_view normalized_store = normalize_store(store);
  const std::string expected_prefix = absl::StrCat(base_key, "/");
  absl::flat_hash_set<std::string> keys;
  for (const auto& sensor_image : proto.sensor_images()) {
    if (!sensor_image.buffer().has_buffer_storage_location()) {
      continue;
    }
    const auto& buf_loc = sensor_image.buffer().buffer_storage_location();
    if (normalize_store(buf_loc.store()) != normalized_store ||
        buf_loc.key().empty()) {
      continue;
    }
    if (!ValidateStorageLocation(buf_loc).ok() ||
        !absl::StartsWith(buf_loc.key(), expected_prefix)) {
      LOG(WARNING) << "Ignoring unexpected prior buffer key '" << buf_loc.key()
                   << "' outside prefix '" << expected_prefix
                   << "' during prior cleanup.";
      continue;
    }
    keys.insert(buf_loc.key());
  }
  return keys;
}

absl::StatusOr<absl::flat_hash_set<std::string>> GetPriorSeparateBufferKeys(
    KeyValueStore& kvstore,
    const intrinsic_proto::kvstore::StorageLocation& location,
    absl::Time deadline) {
  const absl::Duration timeout = ToTimeout(deadline);
  if (timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before reading prior key: ", location.key()));
  }
  const absl::StatusOr<google::protobuf::Any> prior_any =
      kvstore.Get<google::protobuf::Any>(location.key(), timeout);
  if (absl::IsNotFound(prior_any.status())) {
    return absl::flat_hash_set<std::string>{};
  }
  if (absl::IsInvalidArgument(prior_any.status())) {
    LOG(WARNING) << "Prior entry at key '" << location.key()
                 << "' is not a Protobuf message; skipping prior cleanup: "
                 << prior_any.status();
    return absl::flat_hash_set<std::string>{};
  }
  if (!prior_any.ok()) {
    return prior_any.status();
  }
  intrinsic_proto::perception::v1::CaptureResult prior_capture;
  if (!prior_any->UnpackTo(&prior_capture)) {
    LOG(WARNING) << "Prior Protobuf entry at key '" << location.key()
                 << "' has unexpected type '" << prior_any->type_url()
                 << "'; skipping prior cleanup.";
    return absl::flat_hash_set<std::string>{};
  }
  return CollectSeparateBufferKeys(prior_capture, location.store(),
                                   location.key());
}

absl::StatusOr<int> WaitForMetadataKeyDeletion(KeyValueStore& kvstore,
                                               absl::string_view key,
                                               absl::Time deadline) {
  return WaitForKeyDeletion(key, deadline, [&](absl::Duration poll_timeout) {
    const absl::Status status =
        kvstore.Get<google::protobuf::Any>(key, poll_timeout).status();
    // While asynchronous deletion of a stale raw-byte entry is still
    // propagating, `Get<Any>` returns `InvalidArgumentError`; treat it as
    // still present so polling continues until `NotFound`.
    return absl::IsInvalidArgument(status) ? absl::OkStatus() : status;
  });
}

template <typename CaptureResultRef>
absl::StatusOr<intrinsic_proto::perception::v1::CaptureResult>
EncodeSeparateCaptureResult(
    CaptureResultRef&& capture_result,
    const EncodingBySensorId& encoding_by_sensor_id,
    const std::shared_ptr<KeyValueStore>& kvstore,
    const intrinsic_proto::kvstore::StorageLocation& buffer_location,
    absl::Time deadline) {
  const stats::ScopedSpan encode_span("CameraService::EncodeImages");
  auto single_store_factory = [&kvstore](absl::string_view /*store*/)
      -> absl::StatusOr<std::shared_ptr<KeyValueStore>> { return kvstore; };
  return intrinsic_proto::perception::v1::ToProto(
      std::forward<CaptureResultRef>(capture_result), encoding_by_sensor_id,
      KeyValueStoreWriteOptions{
          .kvstore_factory = single_store_factory,
          .storage_location = buffer_location,
          .timeout = ToTimeout(deadline),
          .mode = KeyValueStoreWriteOptions::Mode::kOverwriteUnverified,
      });
}

int DeletePriorBufferKeys(
    KeyValueStore& kvstore,
    const absl::flat_hash_set<std::string>& prior_buffer_keys) {
  int deleted_count = 0;
  for (const std::string& prior_key : prior_buffer_keys) {
    if (const absl::Status status = DeleteKeyIfPresent(kvstore, prior_key);
        !status.ok()) {
      LOG(WARNING) << "Failed to delete prior buffer sub-key '" << prior_key
                   << "': " << status;
    } else {
      ++deleted_count;
    }
  }
  return deleted_count;
}

template <typename CaptureResultRef>
absl::Status StoreSeparateCaptureResultInKeyValueStore(
    CaptureResultRef&& capture_result,
    const EncodingBySensorId& encoding_by_sensor_id,
    const std::shared_ptr<KeyValueStore>& kvstore,
    const intrinsic_proto::kvstore::StorageLocation& location,
    absl::Time deadline) {
  const absl::Time total_start = absl::Now();

  // Inspect prior `<key>` metadata, delete `<key>` and its validated prior
  // `<key>/...` sub-keys upfront (never wildcard `<key>/**`) to keep `1x`
  // router memory without racing against the new generation's `SetRaw` writes,
  // write new buffers under a fresh `<key>/<gen>/<sensor_id>` prefix, poll
  // `WaitForMetadataKeyDeletion` until `<key>` settles as `NotFound`, and
  // commit `<key>` via `kHighConsistency`.
  INTR_ASSIGN_OR_RETURN(
      const absl::flat_hash_set<std::string> prior_buffer_keys,
      GetPriorSeparateBufferKeys(*kvstore, location, deadline));
  if (ToTimeout(deadline) <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before deleting key: ", location.key()));
  }
  INTR_RETURN_IF_ERROR(DeleteKeyIfPresent(*kvstore, location.key()));
  const int prior_deleted = DeletePriorBufferKeys(*kvstore, prior_buffer_keys);

  intrinsic_proto::kvstore::StorageLocation generation_location = location;
  generation_location.set_key(
      KeyValueStore::MakeKey(location.key(), UniqueId()));
  auto rollback_generation =
      absl::MakeCleanup([&kvstore, gen_prefix = generation_location.key()]() {
        const std::string pattern = KeyValueStore::MakeKey(gen_prefix, "**");
        if (const absl::Status status = DeleteKeyIfPresent(*kvstore, pattern);
            !status.ok()) {
          LOG(WARNING) << "Failed to clean up uncommitted generation '"
                       << pattern << "': " << status;
        }
      });

  INTR_ASSIGN_OR_RETURN(
      const intrinsic_proto::perception::v1::CaptureResult capture_result_proto,
      EncodeSeparateCaptureResult(
          std::forward<CaptureResultRef>(capture_result), encoding_by_sensor_id,
          kvstore, generation_location, deadline));

  const stats::ScopedSpan store_span("CameraService::StoreCaptureResult");
  // Wait for the upfront `<key>` delete to settle so `kHighConsistency`'s
  // initial read does not observe stale metadata and falsely abort on
  // `NotFound`.
  INTR_ASSIGN_OR_RETURN(
      const int get_attempts,
      WaitForMetadataKeyDeletion(*kvstore, location.key(), deadline));
  const absl::Duration remaining_timeout = ToTimeout(deadline);
  if (remaining_timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before writing key: ", location.key()));
  }
  // Cancel rollback once `SetWithVerification` is entered: it dispatches the
  // `<key>` write before polling verification, and does not distinguish
  // pre-dispatch transport failures from post-dispatch verification errors
  // (`AbortedError`, `DeadlineExceededError`, or poll `InternalError`). Keeping
  // `<gen>` prevents an in-flight `<key>` write from pointing to deleted
  // sub-keys.
  std::move(rollback_generation).Cancel();
  INTR_RETURN_IF_ERROR(kvstore->SetWithVerification(
      location.key(), capture_result_proto,
      KeyValueStore::SetWithVerificationOptions{
          .mode = KeyValueStore::SetWithVerificationOptions::VerificationMode::
              kHighConsistency,
          .timeout = remaining_timeout,
      }));

  VLOG(1) << "Stored capture result in KVStore at key: " << location.key()
          << " (separate_buffers=1, generation_prefix="
          << generation_location.key() << ", prior_deleted=" << prior_deleted
          << ", poll_attempts=" << get_attempts << ", metadata_bytes="
          << (ABSL_VLOG_IS_ON(1) ? capture_result_proto.ByteSizeLong() : 0)
          << ") in " << (absl::Now() - total_start);
  return absl::OkStatus();
}

absl::Status StoreInlineCaptureResultInKeyValueStore(
    const CaptureResult& capture_result,
    const EncodingBySensorId& encoding_by_sensor_id, KeyValueStore& kvstore,
    const intrinsic_proto::kvstore::StorageLocation& location,
    absl::Time deadline) {
  const absl::Time total_start = absl::Now();
  if (ToTimeout(deadline) <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before deleting key: ", location.key()));
  }
  const std::string delete_pattern =
      KeyValueStore::MakeKey(location.key(), "**");
  INTR_RETURN_IF_ERROR(DeleteKeyIfPresent(kvstore, delete_pattern));

  intrinsic_proto::perception::v1::CaptureResult capture_result_proto;
  {
    const stats::ScopedSpan encode_span("CameraService::EncodeImages");
    INTR_ASSIGN_OR_RETURN(capture_result_proto,
                          intrinsic_proto::perception::v1::ToProto(
                              capture_result, encoding_by_sensor_id));
  }

  const stats::ScopedSpan store_span("CameraService::StoreCaptureResult");
  INTR_ASSIGN_OR_RETURN(
      const int get_attempts,
      WaitForMetadataKeyDeletion(kvstore, location.key(), deadline));
  const absl::Duration remaining_timeout = ToTimeout(deadline);
  if (remaining_timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before writing key: ", location.key()));
  }
  INTR_RETURN_IF_ERROR(kvstore.SetWithVerification(
      location.key(), capture_result_proto,
      KeyValueStore::SetWithVerificationOptions{
          .mode = KeyValueStore::SetWithVerificationOptions::VerificationMode::
              kFirstReply,
          .timeout = remaining_timeout,
      }));

  VLOG(1) << "Stored capture result in KVStore at key: " << location.key()
          << " (separate_buffers=0, delete=" << delete_pattern
          << ", poll_attempts=" << get_attempts << ", metadata_bytes="
          << (ABSL_VLOG_IS_ON(1) ? capture_result_proto.ByteSizeLong() : 0)
          << ") in " << (absl::Now() - total_start);
  return absl::OkStatus();
}

template <typename CaptureResultRef>
absl::Status EncodeAndStoreCaptureResultInKeyValueStore(
    CaptureResultRef&& capture_result,
    const EncodingBySensorId& encoding_by_sensor_id,
    KeyValueStoreFactoryRef kvstore_factory,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  const absl::Time deadline = ToDeadline(kDefaultKeyValueStoreTimeout);
  const auto& location = request.capture_result_location();
  INTR_ASSIGN_OR_RETURN(
      std::shared_ptr<KeyValueStore> kvstore,
      ResolveKeyValueStore(location.store(), kvstore_factory));

  if (request.store_image_buffers_separately()) {
    INTR_RETURN_IF_ERROR(StoreSeparateCaptureResultInKeyValueStore(
        std::forward<CaptureResultRef>(capture_result), encoding_by_sensor_id,
        kvstore, location, deadline));
  } else {
    INTR_RETURN_IF_ERROR(StoreInlineCaptureResultInKeyValueStore(
        capture_result, encoding_by_sensor_id, *kvstore, location, deadline));
  }

  *response.mutable_capture_result_location() = location;
  return absl::OkStatus();
}

template <typename CaptureResultRef>
absl::Status EncodeAndStoreCaptureResultImpl(
    CaptureResultRef&& capture_result, KeyValueStoreFactoryRef kvstore_factory,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  INTR_RETURN_IF_ERROR(ValidateCaptureRequestStorage(request));
  const EncodingBySensorId encoding_by_sensor_id =
      FromProto(request.post_processing_by_sensor_id()).second;
  if (!request.has_capture_result_location()) {
    intrinsic_proto::perception::v1::CaptureResult capture_result_proto;
    {
      const stats::ScopedSpan encode_span("CameraService::EncodeImages");
      INTR_ASSIGN_OR_RETURN(capture_result_proto,
                            intrinsic_proto::perception::v1::ToProto(
                                capture_result, encoding_by_sensor_id));
    }
    const stats::ScopedSpan store_span("CameraService::StoreCaptureResult");
    *response.mutable_capture_result() = std::move(capture_result_proto);
    return absl::OkStatus();
  }
  return EncodeAndStoreCaptureResultInKeyValueStore(
      std::forward<CaptureResultRef>(capture_result), encoding_by_sensor_id,
      kvstore_factory, request, response);
}

template <typename CaptureResultRef>
absl::Status EncodeAndStoreCaptureResultWithPubSubImpl(
    CaptureResultRef&& capture_result, const PubSub& pubsub,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  auto pubsub_kvstore_factory = [&pubsub](absl::string_view store)
      -> absl::StatusOr<std::shared_ptr<KeyValueStore>> {
    std::optional<std::string> store_prefix =
        store.empty() ? std::nullopt : std::make_optional(std::string(store));
    INTR_ASSIGN_OR_RETURN(KeyValueStore kvstore,
                          pubsub.KeyValueStore(std::move(store_prefix)));
    return std::make_shared<KeyValueStore>(std::move(kvstore));
  };
  return EncodeAndStoreCaptureResultImpl(
      std::forward<CaptureResultRef>(capture_result), pubsub_kvstore_factory,
      request, response);
}

}  // namespace

absl::StatusOr<ParsedCaptureRequest> ParseCaptureRequest(
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    absl::Duration default_timeout) {
  if (!request.camera_config().has_identifier()) {
    return absl::InvalidArgumentError(
        "CaptureRequest requires a config with a camera identifier.");
  }
  INTR_ASSIGN_OR_RETURN(
      (auto [camera_config, camera_identifier]),
      intrinsic_proto::perception::v1::FromProto(request.camera_config()));
  absl::Duration timeout = default_timeout;
  if (request.has_timeout()) {
    INTR_ASSIGN_OR_RETURN(timeout, ToAbslDuration(request.timeout()));
  }
  auto [post_processing_by_sensor_id, encoding_by_sensor_id] =
      FromProto(request.post_processing_by_sensor_id());
  return ParsedCaptureRequest{
      .camera_identifier = std::move(camera_identifier),
      .capture_args =
          CaptureArgs{
              .timeout = timeout,
              .sensor_ids = {request.sensor_ids().begin(),
                             request.sensor_ids().end()},
              .camera_config = std::move(camera_config),
              .post_processing_by_sensor_id =
                  std::move(post_processing_by_sensor_id),
          },
      .encoding_by_sensor_id = std::move(encoding_by_sensor_id),
  };
}

void WarnOnUnusedCaptureStreamFields(
    const intrinsic_proto::perception::v1::CaptureRequest& request) {
  std::vector<absl::string_view> unused_fields;
  unused_fields.reserve(3);
  if (request.has_capture_result_location()) {
    unused_fields.push_back("capture_result_location");
  }
  if (request.store_image_buffers_separately()) {
    unused_fields.push_back("store_image_buffers_separately");
  }
  if (request.has_context()) {
    unused_fields.push_back("context");
  }
  if (unused_fields.empty()) {
    return;
  }
  LOG(WARNING) << "CaptureStream publishes inline CaptureResult messages over "
                  "PubSub and ignores unused CaptureRequest field(s): "
               << absl::StrJoin(unused_fields, ", ") << ".";
}

absl::Status ValidateCaptureRequestStorage(
    const intrinsic_proto::perception::v1::CaptureRequest& request) {
  if (!request.has_capture_result_location()) {
    if (request.store_image_buffers_separately()) {
      return absl::InvalidArgumentError(
          "CaptureRequest.store_image_buffers_separately requires "
          "capture_result_location to be set.");
    }
    return absl::OkStatus();
  }
  return ValidateStorageLocation(request.capture_result_location());
}

std::unique_ptr<ConsumerStreamState> AllocateConsumerStreamState(
    absl::string_view base_topic, EncodingBySensorId encoding_by_sensor_id,
    std::vector<bool>& occupied_slots) {
  size_t slot_index = 0;
  while (slot_index < occupied_slots.size() && occupied_slots[slot_index]) {
    ++slot_index;
  }
  if (slot_index == occupied_slots.size()) {
    occupied_slots.push_back(true);
  } else {
    occupied_slots[slot_index] = true;
  }
  return std::make_unique<ConsumerStreamState>(
      absl::StrCat(base_topic, "/stream_", slot_index + 1),
      std::move(encoding_by_sensor_id), slot_index);
}

absl::StatusOr<ImageSourceInterface::CaptureCallback>
CreateBaseTopicPublishingCaptureCallback(const PubSub& pubsub,
                                         absl::string_view base_topic) {
  INTR_ASSIGN_OR_RETURN(
      Publisher publisher,
      pubsub.CreatePublisher(base_topic,
                             TopicConfig{.topic_qos = TopicConfig::Sensor}),
      _.LogError() << "Failed to create base topic publisher.");

  LOG(INFO) << "Generating base topic publishing capture callback for topic: "
            << base_topic;
  return [publisher = std::move(publisher)](
             const CaptureResult& capture) mutable -> absl::Status {
    const absl::StatusOr<bool> has_subscribers =
        publisher.HasMatchingSubscribers();
    if (!has_subscribers.ok()) {
      LOG_EVERY_N_SEC(WARNING, 10)
          << "Failed to check for matching subscribers on base topic "
          << publisher.TopicName() << ": " << has_subscribers.status();
      return absl::OkStatus();
    }
    if (!*has_subscribers) {
      return absl::OkStatus();
    }
    return PublishCaptureResult(publisher, capture);
  };
}

absl::StatusOr<ImageSourceInterface::CaptureCallback>
CreatePublishingCaptureCallback(const PubSub& pubsub,
                                const ConsumerStreamState& consumer_state) {
  INTR_ASSIGN_OR_RETURN(
      Publisher publisher,
      pubsub.CreatePublisher(consumer_state.topic_name(),
                             TopicConfig{.topic_qos = TopicConfig::Sensor}),
      _.LogError() << "Failed to create publisher.");

  LOG(INFO) << "Generating publishing capture callback for topic: "
            << consumer_state.topic_name();
  return [publisher = std::move(publisher),
          encoding_state = consumer_state.encoding_state()](
             const CaptureResult& capture) -> absl::Status {
    return PublishCaptureResult(publisher, capture, encoding_state->Get());
  };
}

ImageSourceInterface::CaptureCallback CreateDebugLogsCaptureCallback(
    absl::string_view camera_log_id) {
  struct SessionStats {
    size_t num_frames = 0;
    absl::Time start_time = absl::InfinitePast();
    absl::Time last_capture_time = absl::InfinitePast();
  };

  LOG(INFO) << "Generating debug capture callback to track stats.";
  return [camera_log_id = std::string(camera_log_id),
          session_stats = SessionStats{}](
             const CaptureResult& capture) mutable -> absl::Status {
    if (session_stats.start_time == absl::InfinitePast()) {
      session_stats.start_time = capture.capture_at;
      session_stats.last_capture_time = capture.capture_at;
    } else {
      ++session_stats.num_frames;
      const absl::Duration last_capture_duration =
          capture.capture_at - session_stats.last_capture_time;
      session_stats.last_capture_time = capture.capture_at;
      const absl::Duration total_duration =
          session_stats.last_capture_time - session_stats.start_time;
      const double average_rate_hz =
          total_duration > absl::ZeroDuration()
              ? session_stats.num_frames / absl::ToDoubleSeconds(total_duration)
              : 0.0;
      const double instant_rate_hz =
          last_capture_duration > absl::ZeroDuration()
              ? 1.0 / absl::ToDoubleSeconds(last_capture_duration)
              : 0.0;

      LOG_EVERY_N_SEC(INFO, 5)
          << "\nCamera: " << camera_log_id << "\n\tRate: " << average_rate_hz
          << "Hz\n\tInstant Rate: " << instant_rate_hz
          << "Hz\n\tFrame count: " << session_stats.num_frames
          << "\n\tLast capture time: " << session_stats.last_capture_time
          << "\n\tDimensions[" << capture.sensor_images.size() << "]: "
          << absl::StrJoin(
                 capture.sensor_images, "\n\t\t",
                 [](std::string* out, const auto& sensor_image) {
                   absl::StrAppend(
                       out, "[", sensor_image.sensor_id(),
                       "]: ", sensor_image.Dimensions().cols, "x",
                       sensor_image.Dimensions().rows, " => ",
                       sensor_image.Dimensions().area(), " pixels (",
                       (sensor_image.Dimensions().area() / 10000) / 100.0,
                       "MP)");
                 });
    }

    return absl::OkStatus();
  };
}

absl::Status EncodeAndStoreCaptureResult(
    const CaptureResult& capture_result,
    KeyValueStoreFactoryRef kvstore_factory,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  return EncodeAndStoreCaptureResultImpl(capture_result, kvstore_factory,
                                         request, response);
}

absl::Status EncodeAndStoreCaptureResult(
    CaptureResult&& capture_result, KeyValueStoreFactoryRef kvstore_factory,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  return EncodeAndStoreCaptureResultImpl(std::move(capture_result),
                                         kvstore_factory, request, response);
}

absl::Status EncodeAndStoreCaptureResult(
    const CaptureResult& capture_result, const PubSub& pubsub,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  return EncodeAndStoreCaptureResultWithPubSubImpl(capture_result, pubsub,
                                                   request, response);
}

absl::Status EncodeAndStoreCaptureResult(
    CaptureResult&& capture_result, const PubSub& pubsub,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  return EncodeAndStoreCaptureResultWithPubSubImpl(std::move(capture_result),
                                                   pubsub, request, response);
}

}  // namespace intrinsic::perception
