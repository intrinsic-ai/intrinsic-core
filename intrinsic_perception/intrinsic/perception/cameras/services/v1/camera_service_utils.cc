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

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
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

absl::Status EncodeAndStoreCaptureResultInKeyValueStore(
    const CaptureResult& capture_result,
    const EncodingBySensorId& encoding_by_sensor_id,
    KeyValueStoreFactoryRef kvstore_factory,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    intrinsic_proto::perception::v1::CaptureResponse& response) {
  const absl::Time total_start = absl::Now();
  const absl::Time deadline = ToDeadline(kDefaultKeyValueStoreTimeout);
  const auto& location = request.capture_result_location();
  if (location.key().empty()) {
    return absl::InvalidArgumentError(
        "CaptureRequest capture_result_location.key is empty.");
  }

  INTR_ASSIGN_OR_RETURN(
      std::shared_ptr<KeyValueStore> kvstore,
      ResolveKeyValueStore(location.store(), kvstore_factory));

  const bool store_image_buffers_separately =
      request.store_image_buffers_separately();
  // Dispatch an async fire-and-forget `Delete("<key>/**")` once upfront so
  // delete propagation overlaps with image encoding below. In Zenoh key
  // expressions, `**` matches zero or more segments (including `<key>`
  // itself), so this single delete removes `<key>` and any prior sensor buffer
  // sub-keys—both when storing separately (`ToProto` with `delete_existing`
  // only deletes `<key>/*`, not `<key>`) and when overwriting a prior
  // separate-buffer capture with inline buffers (where `ToProto` deletes
  // nothing). Deletion propagation is awaited right before each write below:
  // `SetRawBufferWithVerification` polls `WaitForKeyDeletion` for each
  // `<key>/<sensor_id>` sub-key even when `delete_existing` is false, and
  // `WaitForKeyDeletion(location.key(), ...)` waits for `<key>` itself.
  const std::string delete_pattern =
      KeyValueStore::MakeKey(location.key(), "**");
  const absl::Time delete_start = absl::Now();
  INTR_RETURN_IF_ERROR(DeleteKeyIfPresent(*kvstore, delete_pattern));
  const absl::Duration delete_duration = absl::Now() - delete_start;

  intrinsic_proto::perception::v1::CaptureResult capture_result_proto;
  absl::Duration encode_and_set_separate_duration;
  {
    const stats::ScopedSpan encode_span("CameraService::EncodeImages");
    const absl::Time encode_start = absl::Now();
    if (store_image_buffers_separately) {
      auto single_store_factory = [&kvstore](absl::string_view /*store*/)
          -> absl::StatusOr<std::shared_ptr<KeyValueStore>> { return kvstore; };
      INTR_ASSIGN_OR_RETURN(capture_result_proto,
                            intrinsic_proto::perception::v1::ToProto(
                                capture_result, encoding_by_sensor_id,
                                KeyValueStoreWriteOptions{
                                    .kvstore_factory = single_store_factory,
                                    .storage_location = location,
                                    .timeout = ToTimeout(deadline),
                                    // Upfront `<key>/**` already dispatched
                                    // the delete; sub-keys still poll
                                    // `WaitForKeyDeletion` before writing.
                                    .delete_existing = false,
                                }));
    } else {
      INTR_ASSIGN_OR_RETURN(capture_result_proto,
                            intrinsic_proto::perception::v1::ToProto(
                                capture_result, encoding_by_sensor_id));
    }
    encode_and_set_separate_duration = absl::Now() - encode_start;
  }

  const stats::ScopedSpan store_span("CameraService::StoreCaptureResult");
  // `Delete("<key>/**")` above is fire-and-forget, and `ToProto` only polls
  // deletion for `<key>/<sensor_id>` sub-keys. Confirm `<key>` returns
  // `NotFound` before `SetWithVerification(..., kFirstReply)` so `kFirstReply`
  // cannot match the stale previous metadata proto.
  const absl::Time get_start = absl::Now();
  INTR_ASSIGN_OR_RETURN(
      const int get_attempts,
      WaitForKeyDeletion(
          location.key(), deadline, [&](absl::Duration poll_timeout) {
            return kvstore
                ->Get<google::protobuf::Any>(location.key(), poll_timeout)
                .status();
          }));
  const absl::Duration get_duration = absl::Now() - get_start;

  const absl::Duration remaining_timeout = ToTimeout(deadline);
  if (remaining_timeout <= absl::ZeroDuration()) {
    return absl::DeadlineExceededError(
        absl::StrCat("Timed out before writing key: ", location.key()));
  }
  const KeyValueStore::SetWithVerificationOptions set_options{
      .mode = KeyValueStore::SetWithVerificationOptions::VerificationMode::
          kFirstReply,
      .timeout = remaining_timeout,
  };
  const size_t metadata_bytes =
      ABSL_VLOG_IS_ON(1) ? capture_result_proto.ByteSizeLong() : 0;
  const absl::Time set_meta_start = absl::Now();
  INTR_RETURN_IF_ERROR(kvstore->SetWithVerification(
      location.key(), std::move(capture_result_proto), set_options));
  const absl::Duration set_meta_duration = absl::Now() - set_meta_start;
  const absl::Duration total_duration = absl::Now() - total_start;

  VLOG(1) << "Stored capture result in KVStore at key: " << location.key()
          << " (separate_buffers=" << store_image_buffers_separately << ")"
          << " | Delete (" << delete_pattern << "): " << delete_duration
          << (store_image_buffers_separately
                  ? " | ToProto + SetRawWithVerification: "
                  : " | ToProto (inline): ")
          << encode_and_set_separate_duration
          << " | Get (poll NotFound, attempts: " << get_attempts
          << "): " << get_duration
          << " | SetWithVerification (metadata): " << set_meta_duration
          << " | Total: " << total_duration
          << " | Metadata proto size: " << metadata_bytes << " bytes";

  *response.mutable_capture_result_location() = location;
  return absl::OkStatus();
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
  if (!request.has_capture_result_location() &&
      request.store_image_buffers_separately()) {
    return absl::InvalidArgumentError(
        "CaptureRequest.store_image_buffers_separately requires "
        "capture_result_location to be set.");
  }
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
      capture_result, encoding_by_sensor_id, kvstore_factory, request,
      response);
}

absl::Status EncodeAndStoreCaptureResult(
    const CaptureResult& capture_result, const PubSub& pubsub,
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
  return EncodeAndStoreCaptureResult(capture_result, pubsub_kvstore_factory,
                                     request, response);
}

}  // namespace intrinsic::perception
