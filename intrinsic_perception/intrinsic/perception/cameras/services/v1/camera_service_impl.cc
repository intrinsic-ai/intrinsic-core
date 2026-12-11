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

#include "intrinsic/perception/cameras/services/v1/camera_service_impl.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/base/nullability.h"
#include "absl/cleanup/cleanup.h"
#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "grpcpp/server_context.h"
#include "intrinsic/perception/cameras/camera.h"
#include "intrinsic/perception/cameras/camera_identifier.h"
#include "intrinsic/perception/cameras/camera_setting.h"
#include "intrinsic/perception/cameras/camera_setting_access.h"
#include "intrinsic/perception/cameras/camera_setting_properties.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/cameras/image_source_interface.h"
#include "intrinsic/perception/cameras/sensor_information.h"
#include "intrinsic/perception/cameras/services/v1/camera_service_utils.h"
#include "intrinsic/perception/core/encoding.h"
#include "intrinsic/perception/logging/sensor_image.h"
#include "intrinsic/perception/proto/v1/camera_service.pb.h"
#include "intrinsic/perception/proto_conversion/v1/camera_identifier.h"
#include "intrinsic/perception/proto_conversion/v1/camera_service.h"
#include "intrinsic/perception/proto_conversion/v1/camera_settings.h"
#include "intrinsic/platform/pubsub/pubsub.h"
#include "intrinsic/stats/metrics_utils.h"
#include "intrinsic/stats/scoped_span.h"
#include "intrinsic/util/status/status_builder_grpc.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_macros_grpc.h"
#include "opentelemetry/metrics/meter.h"
#include "opentelemetry/metrics/sync_instruments.h"

ABSL_FLAG(
    bool, camera_service_enable_streaming_debug_stats, false,
    "Whether to enable camera streaming debug stat collection and printing.");

namespace intrinsic::perception {

namespace metrics_logging {
namespace {

using ::opentelemetry::metrics::Counter;
using ::opentelemetry::metrics::Gauge;

constexpr char kFramesProcessingRateName[] =
    "intrinsic/perception/camera_stream_frame_rate";
constexpr char kFramesProcessingRateDescription[] =
    "Number of frames processed.";
constexpr char kFramesProcessedName[] =
    "intrinsic/perception/camera_stream_frame_count";
constexpr char kFramesProcessedDescription[] = "Number of frames processed.";
constexpr char kTimeToProcessFrameName[] =
    "intrinsic/perception/camera_stream_frame_time";
constexpr char kTimeToProcessFrameDescription[] =
    "Amount of time spent to process frames.";
constexpr char kNanoSeconds[] = "ns";
constexpr char kHertz[] = "hz";

// Instruments in this file are intentionally released so they remain alive
// for the program's lifetime, avoiding global destructor ordering errors on
// service destruction. Each is a one-time allocation, so this doesn't leak.
Gauge<double>& LogFramesProcessingRate() {
  static Gauge<double>* gauge =
      stats::GetMeter()
          ->CreateDoubleGauge(kFramesProcessingRateName,
                              kFramesProcessingRateDescription, kHertz)
          .release();
  return *gauge;
}

Counter<uint64_t>& LogFramesProcessed() {
  static Counter<uint64_t>* counter =
      stats::GetMeter()
          ->CreateUInt64Counter(kFramesProcessedName,
                                kFramesProcessedDescription, "1")
          .release();
  return *counter;
}

Counter<uint64_t>& LogTimeToProcessFrame() {
  static Counter<uint64_t>* counter =
      stats::GetMeter()
          ->CreateUInt64Counter(kTimeToProcessFrameName,
                                kTimeToProcessFrameDescription, kNanoSeconds)
          .release();
  return *counter;
}

}  // namespace
}  // namespace metrics_logging

void RegisterCameraServiceMetrics() {
  // Eagerly initialize the instruments to register them.
  metrics_logging::LogFramesProcessingRate();
  metrics_logging::LogFramesProcessed();
  metrics_logging::LogTimeToProcessFrame();
}

CameraServiceImpl::CameraServiceImpl(
    absl_nonnull std::shared_ptr<CameraManager> camera_manager,
    std::string_view streaming_topic_name)
    : camera_manager_(std::move(camera_manager)),
      streaming_topic_name_(streaming_topic_name) {}

grpc::Status CameraServiceImpl::ListAvailableCameras(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::
        ListAvailableCamerasRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::ListAvailableCamerasResponse* absl_nonnull
        response) {
  LOG(INFO) << "ListAvailableCameras";
  INTR_ASSIGN_OR_RETURN_GRPC(std::vector<CameraIdentifier> camera_identifiers,
                             Camera::ListAvailableCameras());
  response->mutable_camera_identifiers()->Reserve(camera_identifiers.size());
  for (const CameraIdentifier& camera_identifier : camera_identifiers) {
    *response->add_camera_identifiers() = ToProto(camera_identifier);
  }
  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::DescribeCamera(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::DescribeCameraRequest* absl_nonnull
        request,
    intrinsic_proto::perception::v1::DescribeCameraResponse* absl_nonnull
        response) {
  LOG(INFO) << "DescribeCamera: " << request->ShortDebugString();
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "DescribeCamera() requires a camera identifier.";
  }
  INTR_ASSIGN_OR_RETURN_GRPC(
      const std::shared_ptr<ConcurrentCamera> camera,
      camera_manager_->Get(FromProto(request->camera_identifier())));
  INTR_ASSIGN_OR_RETURN_GRPC(const DescribeCameraResponse response_struct,
                             camera->Call(&Camera::DescribeCamera));
  response->mutable_sensors()->Reserve(response_struct.sensors.size());
  for (const SensorInformation& info : response_struct.sensors) {
    *response->add_sensors() = ToProto(info);
  }
  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::Capture(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::CaptureRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::CaptureResponse* absl_nonnull response) {
  LOG(INFO) << "Capture: " << request->ShortDebugString();
  const absl::Time capture_start_time = absl::Now();
  INTR_ASSIGN_OR_RETURN_GRPC(const ParsedCaptureRequest parsed_request,
                             ParseCaptureRequest(*request));
  INTR_RETURN_IF_ERROR_GRPC(ValidateCaptureRequestStorage(*request));
  const CameraIdentifier& camera_identifier = parsed_request.camera_identifier;
  CaptureResult capture;
  {
    // Measure time to grab a frame from the camera.
    const stats::ScopedSpan span("Camera::Capture", context);
    INTR_ASSIGN_OR_RETURN_GRPC(const std::shared_ptr<ConcurrentCamera> camera,
                               camera_manager_->Get(camera_identifier));
    INTR_ASSIGN_OR_RETURN_GRPC(
        capture, camera->Call(&Camera::Capture, parsed_request.capture_args));
  }
  const absl::Time capture_at = capture.capture_at;
  if (request->has_context()) {
    const stats::ScopedSpan span("LogCaptureResult", context);
    INTR_RETURN_IF_ERROR_GRPC(
        LogSensorImages(executor_, capture.sensor_images,
                        absl::StrCat(kCameraServiceLoggerPrefix,
                                     CanonicalString(camera_identifier)),
                        request->context())
            .status());
  }
  {
    const stats::ScopedSpan span("EncodeAndStoreCaptureResult", context);
    INTR_RETURN_IF_ERROR_GRPC(EncodeAndStoreCaptureResult(
        std::move(capture), pubsub_, *request, *response));
  }
  const absl::Duration capture_duration = absl::Now() - capture_start_time;
  LOG(INFO) << "Captured from image source at " << capture_at << " in "
            << capture_duration << ".";
  return grpc::Status::OK;
}

namespace {

ImageSourceInterface::CaptureCallback CreateMetricsCaptureCallback() {
  struct SessionStats {
    bool is_started = false;
    absl::Time last_capture_time;
  };

  LOG(INFO) << "Generating capture callback to track metrics.";
  return [session_stats = SessionStats{}](
             const CaptureResult& capture) mutable -> absl::Status {
    if (!session_stats.is_started) {
      session_stats.last_capture_time = capture.capture_at;
      session_stats.is_started = true;
    } else {
      absl::Duration last_capture_duration =
          capture.capture_at - session_stats.last_capture_time;
      session_stats.last_capture_time = capture.capture_at;

      // Record the instant rate to the OpenTelemetry metrics.
      // TODO(b/442910605): The metrics are not currently propagated to pantheon
      metrics_logging::LogFramesProcessed().Add(1);
      if (last_capture_duration > absl::ZeroDuration()) {
        metrics_logging::LogFramesProcessingRate().Record(
            1.0 / absl::ToDoubleSeconds(last_capture_duration));
      }
      metrics_logging::LogTimeToProcessFrame().Add(absl::ToInt64Nanoseconds(
          std::max(absl::ZeroDuration(), last_capture_duration)));
    }

    return absl::OkStatus();
  };
}

std::function<void()> MakeCaptureCallbackRemover(
    std::shared_ptr<ConcurrentCamera> camera,
    ImageSourceInterface::CallbackToken token, absl::string_view label) {
  return [camera = std::move(camera), token = std::move(token),
          label = std::string(label)]() {
    if (absl::Status status = camera->Call</*error_on_disabled=*/false>(
            &Camera::RemoveCaptureCallback, token);
        !status.ok()) {
      LOG(WARNING) << "Failed to remove " << label
                   << " capture callback: " << status;
    }
  };
}

// Applies any changed camera settings from `consumer_capture_args` to the
// active stream and replaces an existing consumer's post-processing, sensor
// IDs, and encoding wholesale.
absl::Status UpdateStreamConsumer(ConcurrentCamera& camera,
                                  CaptureArgs consumer_capture_args,
                                  EncodingBySensorId encoding_by_sensor_id,
                                  ConsumerStreamState& consumer_state) {
  INTR_RETURN_IF_ERROR(
      camera.Call(&Camera::ApplyCameraSettings,
                  consumer_capture_args.camera_config.camera_settings));
  INTR_RETURN_IF_ERROR(camera.Call(
      &Camera::UpdateCaptureCallbackOptions, consumer_state.callback_token(),
      CaptureCallbackOptions{
          .post_processing_by_sensor_id =
              std::move(consumer_capture_args.post_processing_by_sensor_id),
          .sensor_ids = std::move(consumer_capture_args.sensor_ids),
      }));
  consumer_state.UpdateEncodingBySensorId(std::move(encoding_by_sensor_id));
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<std::function<void()>> CameraServiceImpl::StartCameraStream(
    const StreamingSession& session, const CaptureArgs& stream_capture_args) {
  const CameraIdentifier& camera_identifier = session.camera_identifier;
  const std::shared_ptr<ConcurrentCamera>& camera = session.camera;
  LOG(INFO) << "Starting streaming for camera: " << camera_identifier;

  // Get the callback for uploading metrics.
  // TODO(b/442910605): The metrics are not currently propagated to pantheon
  ImageSourceInterface::CaptureCallback metrics_callback =
      CreateMetricsCaptureCallback();
  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CaptureCallback base_publishing_callback,
      CreateBaseTopicPublishingCaptureCallback(pubsub_, streaming_topic_name_));

  ImageSourceInterface::CaptureCallback debug_callback;
  if (absl::GetFlag(FLAGS_camera_service_enable_streaming_debug_stats)) {
    debug_callback =
        CreateDebugLogsCaptureCallback(CanonicalString(camera_identifier));
  }
  ImageSourceInterface::CaptureCallback session_callback =
      [base_publishing_callback = std::move(base_publishing_callback),
       metrics_callback = std::move(metrics_callback),
       debug_callback = std::move(debug_callback)](
          const CaptureResult& capture) mutable -> absl::Status {
    INTR_RETURN_IF_ERROR(base_publishing_callback(capture));
    INTR_RETURN_IF_ERROR(metrics_callback(capture));
    if (debug_callback) {
      INTR_RETURN_IF_ERROR(debug_callback(capture));
    }
    return absl::OkStatus();
  };

  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CallbackToken session_callback_token,
      camera->Call(&Camera::AddCaptureCallback, std::move(session_callback),
                   /*options=*/std::nullopt));

  std::function<void()> cleanup_session_callbacks =
      MakeCaptureCallbackRemover(camera, session_callback_token, "session");

  if (absl::Status status =
          camera->Call(&Camera::StartStream, stream_capture_args);
      !status.ok()) {
    // If we failed to start the stream, remove the added session callback
    // before returning the error.
    cleanup_session_callbacks();
    return status;
  }

  return
      [camera, cleanup_session_callbacks = std::move(cleanup_session_callbacks),
       camera_identifier]() {
        LOG(INFO) << "Closing stream for camera: " << camera_identifier;
        if (absl::Status status =
                camera->Call</*error_on_disabled=*/false>(&Camera::StopStream);
            !status.ok()) {
          LOG(ERROR) << "Failed to stop stream: " << status;
        }
        cleanup_session_callbacks();
        LOG(INFO) << "Stream closed for camera: " << camera_identifier;
      };
}

absl::StatusOr<std::unique_ptr<ConsumerStreamState>>
CameraServiceImpl::RegisterStreamConsumer(
    const CameraIdentifier& camera_identifier,
    const std::shared_ptr<ConcurrentCamera>& camera,
    CaptureArgs consumer_capture_args,
    EncodingBySensorId encoding_by_sensor_id) {
  absl::MutexLock lock(streaming_mutex_);
  if (streaming_session_.has_value() &&
      streaming_session_->camera_identifier != camera_identifier) {
    return absl::FailedPreconditionError(
        "CaptureStream() with a different camera identifier is not allowed "
        "while already streaming.");
  }
  if (!streaming_session_.has_value()) {
    streaming_session_.emplace(StreamingSession{
        .camera_identifier = camera_identifier,
        .camera = camera,
    });
  } else if (streaming_session_->cleanup) {
    INTR_RETURN_IF_ERROR(streaming_session_->camera->Call(
        &Camera::CheckStreamSettingsCompatibility,
        consumer_capture_args.camera_config.camera_settings));
  }
  const absl::Cleanup cleanup_unstarted_session =
      [&]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(streaming_mutex_) {
        if (streaming_session_.has_value() && !streaming_session_->cleanup) {
          streaming_session_.reset();
        }
      };

  std::unique_ptr<ConsumerStreamState> consumer_state =
      AllocateConsumerStreamState(streaming_topic_name_,
                                  std::move(encoding_by_sensor_id),
                                  streaming_session_->occupied_consumer_slots);
  const size_t slot_index = consumer_state->slot_index();
  absl::Cleanup release_slot_on_error =
      [&]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(streaming_mutex_) {
        if (streaming_session_.has_value() &&
            slot_index < streaming_session_->occupied_consumer_slots.size()) {
          streaming_session_->occupied_consumer_slots[slot_index] = false;
        }
      };

  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CaptureCallback publishing_callback,
      CreatePublishingCaptureCallback(pubsub_, *consumer_state));
  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CallbackToken callback_token,
      streaming_session_->camera->Call(
          &Camera::AddCaptureCallback, std::move(publishing_callback),
          CaptureCallbackOptions{
              .post_processing_by_sensor_id =
                  std::move(consumer_capture_args.post_processing_by_sensor_id),
              .sensor_ids = std::move(consumer_capture_args.sensor_ids),
          }));
  consumer_state->set_callback_token(std::move(callback_token));
  std::function<void()> remove_consumer_callback = MakeCaptureCallbackRemover(
      streaming_session_->camera, consumer_state->callback_token(), "consumer");

  if (!streaming_session_->cleanup) {
    CaptureArgs stream_capture_args{
        .timeout = consumer_capture_args.timeout,
        .sensor_ids = {},
        .camera_config = std::move(consumer_capture_args.camera_config),
        .post_processing_by_sensor_id = {},
    };
    absl::StatusOr<std::function<void()>> session_cleanup =
        StartCameraStream(*streaming_session_, stream_capture_args);
    if (!session_cleanup.ok()) {
      remove_consumer_callback();
      return session_cleanup.status();
    }
    streaming_session_->cleanup = *std::move(session_cleanup);
  }

  std::move(release_slot_on_error).Cancel();
  consumer_state->set_cleanup(
      [this, slot_index,
       remove_consumer_callback = std::move(remove_consumer_callback)]() {
        absl::MutexLock lock(streaming_mutex_);
        remove_consumer_callback();
        if (streaming_session_.has_value()) {
          if (slot_index < streaming_session_->occupied_consumer_slots.size()) {
            streaming_session_->occupied_consumer_slots[slot_index] = false;
          }
          if (!absl::c_any_of(streaming_session_->occupied_consumer_slots,
                              [](bool occupied) { return occupied; })) {
            streaming_session_.reset();
          }
        }
      });

  return consumer_state;
}

grpc::Status CameraServiceImpl::CaptureStream(
    grpc::ServerContext* absl_nonnull context,
    grpc::ServerReaderWriter<
        intrinsic_proto::perception::v1::CaptureStreamResponse,
        intrinsic_proto::perception::v1::CaptureRequest>* absl_nonnull stream) {
  intrinsic_proto::perception::v1::CaptureRequest initial_request;
  if (!stream->Read(&initial_request)) {
    LOG(WARNING) << "Failed to read initial CaptureStream request.";
    return grpc::Status::CANCELLED;
  }

  LOG(INFO) << "CaptureStream: " << initial_request.ShortDebugString();
  if (streaming_topic_name_.empty()) {
    return FailedPreconditionErrorBuilderGrpc().LogError()
           << "Failed to get the instance name for the camera.";
  }

  INTR_ASSIGN_OR_RETURN_GRPC(ParsedCaptureRequest parsed_request,
                             ParseCaptureRequest(initial_request),
                             _.LogError());
  WarnOnUnusedCaptureStreamFields(initial_request);
  const CameraIdentifier& camera_identifier = parsed_request.camera_identifier;
  INTR_ASSIGN_OR_RETURN_GRPC(const std::shared_ptr<ConcurrentCamera> camera,
                             camera_manager_->Get(camera_identifier));

  INTR_ASSIGN_OR_RETURN_GRPC(
      std::unique_ptr<ConsumerStreamState> consumer_state,
      RegisterStreamConsumer(camera_identifier, camera,
                             std::move(parsed_request.capture_args),
                             std::move(parsed_request.encoding_by_sensor_id)),
      _.LogError());

  intrinsic_proto::perception::v1::CaptureStreamResponse response_proto;
  response_proto.set_topic_name(consumer_state->topic_name());

  if (!stream->Write(response_proto)) {
    LOG(WARNING) << "Failed to write initial response proto.";
    return grpc::Status::CANCELLED;
  }

  intrinsic_proto::perception::v1::CaptureRequest updated_request;
  while (stream->Read(&updated_request)) {
    LOG(INFO) << "CaptureStream update: " << updated_request.ShortDebugString();
    INTR_ASSIGN_OR_RETURN_GRPC(ParsedCaptureRequest parsed_update,
                               ParseCaptureRequest(updated_request),
                               _.LogError());
    WarnOnUnusedCaptureStreamFields(updated_request);
    if (parsed_update.camera_identifier != camera_identifier) {
      return FailedPreconditionErrorBuilderGrpc().LogError()
             << "CaptureStream() update cannot change camera identifier.";
    }
    INTR_RETURN_IF_ERROR_GRPC(
        UpdateStreamConsumer(*camera, std::move(parsed_update.capture_args),
                             std::move(parsed_update.encoding_by_sensor_id),
                             *consumer_state))
            .LogError()
        << "Failed to update capture callback args";

    if (!stream->Write(response_proto)) {
      LOG(WARNING) << "Failed to write updated response proto.";
      return grpc::Status::CANCELLED;
    }
  }

  while (!context->IsCancelled() && stream->Write(response_proto)) {
    // TODO(b/415118180): Keep the stream alive for legacy clients that
    // half-close their write stream via WritesDone() after sending the initial
    // CaptureRequest.
    absl::SleepFor(absl::Milliseconds(100));
  }

  // When we get here, we are done with the streaming session as far as this
  // caller is concerned. Destroying `consumer_state` removes this caller's
  // publishing callback, and if it is the last active consumer, stops the
  // hardware stream and resets `streaming_session_`.

  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::ReadCameraSettingAccess(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::
        ReadCameraSettingAccessRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::
        ReadCameraSettingAccessResponse* absl_nonnull response) {
  LOG(INFO) << "ReadCameraSettingAccess: " << request->ShortDebugString();
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "ReadCameraSettingAccess() requires a camera identifier.";
  }
  INTR_ASSIGN_OR_RETURN_GRPC(
      const std::shared_ptr<ConcurrentCamera> camera,
      camera_manager_->Get(FromProto(request->camera_identifier())));
  INTR_ASSIGN_OR_RETURN_GRPC(
      const CameraSettingAccess access,
      camera->Call(&Camera::ReadCameraSettingAccess, request->name()),
      _.LogError());
  *response->mutable_access() = ToProto(access);
  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::ReadCameraSettingProperties(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::
        ReadCameraSettingPropertiesRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::
        ReadCameraSettingPropertiesResponse* absl_nonnull response) {
  LOG(INFO) << "ReadCameraSettingProperties: " << request->ShortDebugString();
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "ReadCameraSettingProperties() requires a camera identifier.";
  }
  INTR_ASSIGN_OR_RETURN_GRPC(
      const std::shared_ptr<ConcurrentCamera> camera,
      camera_manager_->Get(FromProto(request->camera_identifier())));
  INTR_ASSIGN_OR_RETURN_GRPC(
      const CameraSettingProperties properties,
      camera->Call(&Camera::ReadCameraSettingProperties, request->name()),
      _.LogError());
  *response->mutable_properties() = ToProto(properties);
  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::ReadCameraSetting(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::
        ReadCameraSettingRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::ReadCameraSettingResponse* absl_nonnull
        response) {
  LOG(INFO) << "ReadCameraSetting: " << request->ShortDebugString();
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "ReadCameraSetting() requires a camera identifier.";
  }
  INTR_ASSIGN_OR_RETURN_GRPC(
      const std::shared_ptr<ConcurrentCamera> camera,
      camera_manager_->Get(FromProto(request->camera_identifier())));
  INTR_ASSIGN_OR_RETURN_GRPC(
      const CameraSetting setting,
      camera->Call(&Camera::ReadCameraSetting, request->name()));
  *response->mutable_setting() = ToProto(setting);
  return grpc::Status::OK;
}

grpc::Status CameraServiceImpl::UpdateCameraSetting(
    grpc::ServerContext* absl_nonnull context,
    const intrinsic_proto::perception::v1::
        UpdateCameraSettingRequest* absl_nonnull request,
    intrinsic_proto::perception::v1::UpdateCameraSettingResponse* absl_nonnull
        response) {
  LOG(INFO) << "UpdateCameraSetting: " << request->ShortDebugString();
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "UpdateCameraSetting() requires a camera identifier.";
  }

  INTR_ASSIGN_OR_RETURN_GRPC(
      const std::shared_ptr<ConcurrentCamera> camera,
      camera_manager_->Get(FromProto(request->camera_identifier())));
  INTR_RETURN_IF_ERROR_GRPC(
      camera->Call(&Camera::UpdateCameraSetting, FromProto(request->setting())))
      .LogError();
  return grpc::Status::OK;
}

}  // namespace intrinsic::perception
