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

#include "intrinsic/simulation/gazebo/plugins/cameras/camera_service.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/cleanup/cleanup.h"
#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/flags/flag.h"
#include "absl/functional/bind_front.h"
#include "absl/functional/overload.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "grpcpp/support/sync_stream.h"
#include "intrinsic/assets/id_utils.h"
#include "intrinsic/perception/cameras/camera_config.h"
#include "intrinsic/perception/cameras/camera_identifier.h"
#include "intrinsic/perception/cameras/camera_setting.h"
#include "intrinsic/perception/cameras/camera_setting_properties.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/cameras/genicam/feature_names.h"
#include "intrinsic/perception/cameras/image_source.h"
#include "intrinsic/perception/cameras/image_source_interface.h"
#include "intrinsic/perception/cameras/sensor_image.h"
#include "intrinsic/perception/cameras/services/v1/camera_service_utils.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/encoding.h"
#include "intrinsic/perception/core/intrinsic_params.h"
#include "intrinsic/perception/core/post_processing.h"
#include "intrinsic/perception/logging/sensor_image.h"
#include "intrinsic/perception/proto/v1/camera_config.pb.h"
#include "intrinsic/perception/proto/v1/camera_identifier.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.grpc.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.pb.h"
#include "intrinsic/perception/proto_conversion/v1/camera_config.h"
#include "intrinsic/perception/proto_conversion/v1/camera_identifier.h"
#include "intrinsic/perception/proto_conversion/v1/camera_settings.h"
#include "intrinsic/platform/pubsub/pubsub.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_builder_grpc.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_macros_grpc.h"
#include "intrinsic/util/thread/stop_token.h"

ABSL_FLAG(
    bool, gazebo_camera_service_enable_streaming_debug_stats, false,
    "Whether to enable camera streaming debug stat collection and printing.");

namespace intrinsic {
namespace perception {

namespace {

absl::Status VerifyIntrinsicParams(
    const CameraConfig& requested_config,
    const intrinsic_proto::perception::v1::CameraConfig&
        matched_camera_config) {
  INTR_ASSIGN_OR_RETURN(
      (const auto [matched_config, unused_identifier]),
      intrinsic_proto::perception::v1::FromProto(matched_camera_config));
  for (const auto& [requested_sensor_id, requested_sensor_params] :
       requested_config.camera_params_by_sensor_id) {
    // If only intrinsic parameters for a single sensor with the fallback id
    // are provided, we assume the simulated camera to have the same
    // intrinsic parameters for all sensors.
    if (requested_sensor_id == ImageSourceInterface::kFallbackSensorId) {
      for (const auto& [matched_sensor_id, matched_sensor_params] :
           matched_config.camera_params_by_sensor_id) {
        INTR_RETURN_IF_ERROR(
            IntrinsicParamsNear(requested_sensor_params.intrinsic_params,
                                matched_sensor_params.intrinsic_params, 1e-5))
                .SetCode(absl::StatusCode::kInvalidArgument)
            << "Requested intrinsic parameters do not match the intrinsic "
               "parameters which are used in simulation."
            << "\nRequested (sensor id " << requested_sensor_id << "):\n"
            << requested_sensor_params.intrinsic_params
            << "\nSimulation (sensor id " << matched_sensor_id << "):\n"
            << matched_sensor_params.intrinsic_params;
      }
    } else {
      const auto matched_it =
          matched_config.camera_params_by_sensor_id.find(requested_sensor_id);
      if (matched_it == matched_config.camera_params_by_sensor_id.end()) {
        LOG(WARNING) << "Requested sensor id " << requested_sensor_id
                     << " is not present in the camera config which is used in "
                        "simulation.";
        continue;
      }
      INTR_RETURN_IF_ERROR(
          IntrinsicParamsNear(requested_sensor_params.intrinsic_params,
                              matched_it->second.intrinsic_params, 1e-5))
              .SetCode(absl::StatusCode::kInvalidArgument)
          << "Requested intrinsic parameters do not match the intrinsic "
             "parameters which are used in simulation."
          << "\nRequested (sensor id " << requested_sensor_id << "):\n"
          << requested_sensor_params.intrinsic_params
          << "\nSimulation (sensor id " << matched_it->first << "):\n"
          << matched_it->second.intrinsic_params;
    }
  }
  return absl::OkStatus();
}

bool IsDimensionSetting(absl::string_view name) {
  return name == genicam::kWidth || name == genicam::kHeight ||
         name == genicam::kSensorWidth || name == genicam::kSensorHeight;
}

absl::StatusOr<int64_t> GetDimensionSettingValue(
    absl::string_view name,
    const intrinsic_proto::perception::v1::CameraConfig& camera_config) {
  INTR_RET_CHECK(!camera_config.sensor_configs().empty());
  // TODO(feuer): Add support for selecting a sensor.
  const auto& dimensions = camera_config.sensor_configs(0)
                               .camera_params()
                               .intrinsic_params()
                               .dimensions();
  return (name == genicam::kWidth || name == genicam::kSensorWidth)
             ? dimensions.cols()
             : dimensions.rows();
}

absl::StatusOr<ParsedCaptureRequest> ParseGazeboCaptureRequest(
    const intrinsic_proto::perception::v1::CaptureRequest& request) {
  INTR_ASSIGN_OR_RETURN(
      ParsedCaptureRequest parsed_request,
      ParseCaptureRequest(request, kGazeboDefaultCaptureTimeout));

  // In slow-running or complex simulations, rendering camera images can take
  // much longer than real-time hardware capture timeouts, so ensure we wait at
  // least `kGazeboDefaultCaptureTimeout`.
  parsed_request.capture_args.timeout = std::max(
      parsed_request.capture_args.timeout, kGazeboDefaultCaptureTimeout);

  // Deduplicate sensor_ids so `ImageSource` does not fail on duplicate IDs
  // (`ImageSource` only uses `sensor_ids` for set membership, not ordering).
  absl::c_sort(parsed_request.capture_args.sensor_ids);
  parsed_request.capture_args.sensor_ids.erase(
      std::unique(parsed_request.capture_args.sensor_ids.begin(),
                  parsed_request.capture_args.sensor_ids.end()),
      parsed_request.capture_args.sensor_ids.end());

  // Gazebo does not support camera distortion yet and simulated images are
  // already undistorted, so strip any distortion parameters from the request to
  // avoid undistorting simulated images again in `ImageSource`.
  for (auto& [unused_sensor_id, camera_params] :
       parsed_request.capture_args.camera_config.camera_params_by_sensor_id) {
    camera_params.distortion_params = std::nullopt;
  }

  return parsed_request;
}

// Applies any changed camera settings from `consumer_capture_args` to the
// active stream and replaces an existing consumer's post-processing, sensor
// IDs, and encoding wholesale.
absl::Status UpdateStreamConsumer(GazeboCameraConnection& camera,
                                  CaptureArgs consumer_capture_args,
                                  EncodingBySensorId encoding_by_sensor_id,
                                  ConsumerStreamState& consumer_state) {
  INTR_RETURN_IF_ERROR(camera.ApplyCameraSettings(
      consumer_capture_args.camera_config.camera_settings));
  INTR_RETURN_IF_ERROR(camera.UpdateCaptureCallbackOptions(
      consumer_state.callback_token(),
      CaptureCallbackOptions{
          .post_processing_by_sensor_id =
              std::move(consumer_capture_args.post_processing_by_sensor_id),
          .sensor_ids = std::move(consumer_capture_args.sensor_ids),
      }));
  consumer_state.UpdateEncodingBySensorId(std::move(encoding_by_sensor_id));
  return absl::OkStatus();
}

}  // namespace

GazeboCameraConnection::GazeboCameraConnection(
    const intrinsic_proto::perception::v1::DescribeCameraResponse&
        camera_description,
    const intrinsic_proto::perception::v1::CameraConfig& camera_config,
    const SetActiveFunction& set_active_function,
    absl::string_view instance_name)
    : camera_description_(camera_description),
      camera_config_(camera_config),
      set_active_function_(set_active_function),
      instance_name_(instance_name) {
  set_active_function(false, {});

  camera_handle_ = CanonicalString(
      intrinsic_proto::perception::v1::FromProto(camera_config_.identifier()));

  for (const auto& proto_setting : camera_config_.camera_settings()) {
    if (!proto_setting.name().empty() &&
        !IsDimensionSetting(proto_setting.name())) {
      CameraSetting setting =
          intrinsic_proto::perception::v1::FromProto(proto_setting);
      if (!std::holds_alternative<std::monostate>(setting.value)) {
        settings_[proto_setting.name()] = std::move(setting);
      }
    }
  }
}

void GazeboCameraConnection::SetUnregisterFunction(
    const UnregisterFunction& unregister_function) {
  unregister_function_ = unregister_function;
}

GazeboCameraConnection::~GazeboCameraConnection() {
  if (unregister_function_) {
    if (auto status = unregister_function_(camera_handle()); !status.ok()) {
      LOG(ERROR) << absl::StrFormat(
          "Failed to remove camera with handle '%s' from service. Error: %s",
          camera_handle(), status.message());
    }
  }
  {
    // Lock data mutex and set stopped_ true to signal to threads waiting on
    // new data that the connection has been stopped.
    absl::MutexLock lock(mutex_);
    stopped_ = true;
  }

  // Ensure we stop the streaming thread if we had one.
  if (auto status = StopStream(); !status.ok()) {
    LOG(WARNING) << "Error while trying to stop streaming thread: " << status;
  }

  // Lock request mutex to ensure all pending requests are finished before
  // destroying the connection.
  absl::MutexLock request_lock(request_mutex_);
}

absl::StatusOr<std::vector<intrinsic::perception::SensorImage>>
GazeboCameraConnection::WaitForNewSensorImages(
    const absl::flat_hash_set<int64_t>& sensor_ids, absl::Duration timeout) {
  // We allow only one thread at a time to query sensor images since we don't
  // expect many clients to pull images in parallel. If that assumption changes
  // we have to reiterate on this approach.
  absl::MutexLock lock(request_mutex_);

  // A real camera may support more sensor ids than a simulated one. Discard the
  // sensor ids that are not supported by the simulated camera.
  absl::flat_hash_set<int64_t> available_sensor_ids;
  available_sensor_ids.reserve(camera_description_.sensors_size());
  for (const auto& sensor_information : camera_description_.sensors()) {
    available_sensor_ids.insert(sensor_information.id());
  }
  absl::flat_hash_set<int64_t> filtered_sensor_ids;
  for (const int64_t sensor_id : sensor_ids) {
    if (available_sensor_ids.contains(sensor_id)) {
      filtered_sensor_ids.insert(sensor_id);
    } else {
      LOG(WARNING) << "Requested sensor id " << sensor_id
                   << " is not present in the simulated camera description.";
    }
  }
  if (!sensor_ids.empty() && filtered_sensor_ids.empty()) {
    return std::vector<intrinsic::perception::SensorImage>{};
  }

  {
    absl::MutexLock data_lock(mutex_);
    if (stopped_) {
      return absl::AbortedError(
          "Camera connection stopped, cannot get new sensor images.");
    }
    if (stream_stopping_count_ > 0) {
      return absl::CancelledError(
          "Cancelled while waiting for new sensor images.");
    }
  }

  // Activate the sensor and make sure we deactivate immediately after we
  // receive sensor images.
  const absl::Time start_time = absl::Now();
  if (!set_active_function_(true, filtered_sensor_ids)) {
    return absl::UnavailableError("Unable to activate sensors");
  }
  auto deactivate_deferrer =
      absl::MakeCleanup([this]() { set_active_function_(false, {}); });

  absl::MutexLock data_lock(mutex_);
  auto sensor_images_are_ready_or_stopped = [this, start_time,
                                             &filtered_sensor_ids] {
    mutex_.AssertReaderHeld();

    if (stopped_ || stream_stopping_count_ > 0) {
      return true;
    }

    if (last_sensor_images_.empty()) {
      return false;
    }

    for (const auto& sensor_image : last_sensor_images_) {
      if ((filtered_sensor_ids.empty() ||
           filtered_sensor_ids.contains(sensor_image.sensor_id())) &&
          sensor_image.acquisition_time() < start_time) {
        return false;
      }
    }
    return true;
  };
  absl::Condition cond(&sensor_images_are_ready_or_stopped);
  if (mutex_.AwaitWithTimeout(cond, timeout)) {
    if (stopped_) {
      return absl::AbortedError(
          "Camera connection stopped, cannot get new sensor images.");
    }
    if (stream_stopping_count_ > 0) {
      return absl::CancelledError(
          "Cancelled while waiting for new sensor images.");
    }

    std::vector<intrinsic::perception::SensorImage> sensor_images;
    std::swap(sensor_images, last_sensor_images_);

    // If we have sensor ids list we should only return sensor images for
    // those ids.
    if (!filtered_sensor_ids.empty()) {
      std::erase_if(sensor_images, [&filtered_sensor_ids](
                                       const SensorImage& sensor_image) {
        return !filtered_sensor_ids.contains(sensor_image.sensor_id());
      });
    }

    return sensor_images;
  }
  return absl::DeadlineExceededError("No new sensors images available");
}

void GazeboCameraConnection::SetCurrentSensorImages(
    std::vector<SensorImage> sensor_images) {
  absl::MutexLock lock(mutex_);
  std::swap(last_sensor_images_, sensor_images);
}

const intrinsic_proto::perception::v1::DescribeCameraResponse&
GazeboCameraConnection::camera_description() const {
  return camera_description_;
}

const intrinsic_proto::perception::v1::CameraConfig&
GazeboCameraConnection::camera_config() const {
  return camera_config_;
}

const std::string& GazeboCameraConnection::camera_handle() const {
  return camera_handle_;
}

const std::string& GazeboCameraConnection::instance_name() const {
  return instance_name_;
}

absl::StatusOr<CameraSettingProperties>
GazeboCameraConnection::ReadCameraSettingPropertiesImpl(
    absl::string_view name) const {
  if (IsDimensionSetting(name)) {
    INTR_ASSIGN_OR_RETURN(const int64_t value,
                          GetDimensionSettingValue(name, camera_config_));
    return CameraSettingProperties{
        .name = std::string(name),
        .properties =
            CameraSettingProperties::Integer{
                .range =
                    CameraSettingProperties::Integer::Range{
                        .minimum = value,
                        .maximum = value,
                    },
                .increment = 1,
            },
    };
  }
  absl::MutexLock lock(mutex_);
  const auto it = settings_.find(name);
  if (it == settings_.end()) {
    return absl::NotFoundError(absl::StrFormat(
        "The parameter '%s' is not supported by a camera in simulation.",
        name));
  }
  return CameraSettingProperties{
      .name = std::string(name),
      .properties = std::visit(
          absl::Overload{
              [](const CameraSetting::Integer&)
                  -> CameraSettingProperties::Properties {
                return CameraSettingProperties::Integer{.increment = 1};
              },
              [](const CameraSetting::Float&)
                  -> CameraSettingProperties::Properties {
                return CameraSettingProperties::Float{};
              },
              [](const CameraSetting::Enumeration& val)
                  -> CameraSettingProperties::Properties {
                return CameraSettingProperties::Enumeration{
                    .values = {val.value}};
              },
              [](const auto&) -> CameraSettingProperties::Properties {
                return std::monostate{};
              },
          },
          it->second.value),
  };
}

absl::StatusOr<CameraSetting> GazeboCameraConnection::ReadCameraSettingImpl(
    absl::string_view name) const {
  if (IsDimensionSetting(name)) {
    INTR_ASSIGN_OR_RETURN(const int64_t value,
                          GetDimensionSettingValue(name, camera_config_));
    return CameraSetting{
        .name = std::string(name),
        .value = CameraSetting::Integer{.value = value},
    };
  }
  absl::MutexLock lock(mutex_);
  const auto it = settings_.find(name);
  if (it == settings_.end()) {
    return absl::NotFoundError(absl::StrFormat(
        "The parameter '%s' is not supported by a camera in simulation.",
        name));
  }
  return it->second;
}

absl::Status GazeboCameraConnection::UpdateCameraSettingImpl(
    const CameraSetting& camera_setting) {
  if (IsDimensionSetting(camera_setting.name)) {
    return absl::InvalidArgumentError(absl::StrFormat(
        "Cannot write read-only parameter '%s'.", camera_setting.name));
  }
  if (std::holds_alternative<std::monostate>(camera_setting.value)) {
    return absl::InvalidArgumentError(absl::StrFormat(
        "Camera setting '%s' must specify a value.", camera_setting.name));
  }
  absl::MutexLock lock(mutex_);
  settings_[camera_setting.name] = camera_setting;
  return absl::OkStatus();
}

absl::StatusOr<CaptureResult> GazeboCameraConnection::CaptureImpl(
    absl::Duration timeout, const absl::flat_hash_set<int64_t>& sensor_ids) {
  absl::StatusOr<std::vector<SensorImage>> sensor_images =
      WaitForNewSensorImages(sensor_ids, timeout);
  if (!sensor_images.ok()) {
    // If sensor activation fails immediately (`UnavailableError`), back off
    // briefly so `ImageSource`'s streaming loop does not busy-spin.
    if (absl::IsUnavailable(sensor_images.status())) {
      absl::SleepFor(absl::Milliseconds(100));
    }
    return sensor_images.status();
  }
  if (!sensor_ids.empty() && sensor_images->empty()) {
    bool throttle_empty_stream_capture = false;
    {
      absl::MutexLock lock(mutex_);
      throttle_empty_stream_capture =
          is_streaming_ && !stopped_ && stream_stopping_count_ == 0;
    }
    if (throttle_empty_stream_capture) {
      absl::SleepFor(absl::Milliseconds(100));
      return absl::InvalidArgumentError(
          "None of the requested sensor IDs are present in the simulated "
          "camera description.");
    }
  }
  const absl::Time capture_at = sensor_images->empty()
                                    ? absl::Time()
                                    : (*sensor_images)[0].acquisition_time();
  return CaptureResult{
      .capture_at = capture_at,
      .sensor_images = *std::move(sensor_images),
  };
}

absl::Status GazeboCameraConnection::StartStreamImpl(
    const CaptureArgs& params) {
  {
    absl::MutexLock lock(mutex_);
    is_streaming_ = true;
  }
  absl::Status status = ImageSource::StartStreamImpl(params);
  if (!status.ok()) {
    absl::MutexLock lock(mutex_);
    is_streaming_ = false;
  }
  return status;
}

absl::Status GazeboCameraConnection::StopStreamImpl() {
  {
    absl::MutexLock lock(mutex_);
    ++stream_stopping_count_;
  }
  const absl::Status status = ImageSource::StopStreamImpl();
  {
    absl::MutexLock lock(mutex_);
    --stream_stopping_count_;
    if (stream_stopping_count_ == 0) {
      is_streaming_ = false;
    }
  }
  return status;
}

grpc::Status GazeboCameraGrpcService::ListAvailableCameras(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::ListAvailableCamerasRequest* request,
    intrinsic_proto::perception::v1::ListAvailableCamerasResponse* response) {
  LOG(INFO) << "GazeboCameraGrpcService::ListAvailableCameras(...)";
  absl::MutexLock lock(mutex_);
  for (const auto& camera : cameras_) {
    *response->add_camera_identifiers() =
        camera.second->camera_config().identifier();
  }
  return grpc::Status::OK;
}

grpc::Status GazeboCameraGrpcService::Capture(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::CaptureRequest* request,
    intrinsic_proto::perception::v1::CaptureResponse* response) {
  INTR_ASSIGN_OR_RETURN_GRPC(ParsedCaptureRequest parsed_request,
                             ParseGazeboCaptureRequest(*request));
  INTR_RETURN_IF_ERROR_GRPC(ValidateCaptureRequestStorage(*request));
  const std::string camera_handle =
      CanonicalString(parsed_request.camera_identifier);

  INTR_ASSIGN_OR_RETURN_GRPC(GazeboCameraConnection * camera,
                             GetCameraConnection(camera_handle), _.LogError());

  // Check that the intrinsic parameters in the requested camera config
  // match the ones in the found config.
  INTR_RETURN_IF_ERROR_GRPC(VerifyIntrinsicParams(
      parsed_request.capture_args.camera_config, camera->camera_config()));

  const auto start_capture = absl::Now();
  INTR_ASSIGN_OR_RETURN_GRPC(CaptureResult capture_result,
                             camera->Capture(parsed_request.capture_args),
                             _.LogError());
  LOG(INFO) << "GazeboCameraGrpcService::Capture(...) received sensor images: "
            << absl::Now() - start_capture;

  if (request->has_context()) {
    INTR_RETURN_IF_ERROR_GRPC(
        LogSensorImages(executor_, capture_result.sensor_images,
                        absl::StrCat(kCameraServiceLoggerPrefix, camera_handle),
                        request->context())
            .status());
  }
  INTR_RETURN_IF_ERROR_GRPC(EncodeAndStoreCaptureResult(
      std::move(capture_result), pubsub_, *request, *response));

  return grpc::Status::OK;
}

absl::StatusOr<std::function<void()>>
GazeboCameraGrpcService::StartCameraStream(
    GazeboCameraConnection& camera, absl::string_view base_topic,
    const CaptureArgs& stream_capture_args) {
  const std::string& camera_handle = camera.camera_handle();
  LOG(INFO) << "Starting streaming for camera: " << camera_handle;

  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CaptureCallback base_publishing_callback,
      CreateBaseTopicPublishingCaptureCallback(pubsub_, base_topic));

  ImageSourceInterface::CaptureCallback base_capture_callback;
  if (absl::GetFlag(FLAGS_gazebo_camera_service_enable_streaming_debug_stats)) {
    ImageSourceInterface::CaptureCallback debug_callback =
        CreateDebugLogsCaptureCallback(camera_handle);
    base_capture_callback =
        [base_publishing_callback = std::move(base_publishing_callback),
         debug_callback = std::move(debug_callback)](
            const CaptureResult& capture) mutable -> absl::Status {
      INTR_RETURN_IF_ERROR(base_publishing_callback(capture));
      INTR_RETURN_IF_ERROR(debug_callback(capture));
      return absl::OkStatus();
    };
  } else {
    base_capture_callback = std::move(base_publishing_callback);
  }

  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CallbackToken base_callback_token,
      camera.AddCaptureCallback(std::move(base_capture_callback),
                                /*options=*/std::nullopt),
      _.LogError() << "Failed to add base capture callback with camera");

  absl::Cleanup remove_base_on_error = [&] {
    camera.RemoveCaptureCallback(base_callback_token).IgnoreError();
  };

  INTR_RETURN_IF_ERROR(camera.StartStream(stream_capture_args)).LogError()
      << "Failed to start stream with camera";
  std::move(remove_base_on_error).Cancel();

  return [this, base_callback_token, camera_handle]() {
    LOG(INFO) << "Closing stream for camera: " << camera_handle;
    absl::StatusOr<GazeboCameraConnection*> camera =
        GetCameraConnection(camera_handle);
    if (!camera.ok()) {
      LOG(WARNING) << "Error while getting the camera connection for "
                      "stopping the stream and removing the callbacks: "
                   << camera.status();
      return;
    }

    if (const absl::Status status = (*camera)->StopStream(); !status.ok()) {
      LOG(ERROR) << "Failed to stop stream: " << status;
    } else {
      LOG(INFO) << "Stream closed for camera: " << camera_handle;
    }

    (*camera)->RemoveCaptureCallback(base_callback_token).IgnoreError();
  };
}

absl::StatusOr<std::unique_ptr<ConsumerStreamState>>
GazeboCameraGrpcService::RegisterStreamConsumer(
    GazeboCameraConnection& camera, CaptureArgs consumer_capture_args,
    EncodingBySensorId encoding_by_sensor_id, grpc::ServerContext* context,
    StreamingSession& session) {
  const std::string& camera_handle = camera.camera_handle();

  absl::MutexLock lock(session.mutex);
  if (session.stop_source.stop_requested()) {
    return absl::AbortedError("Streaming session has been stopped.");
  }
  if (session.cleanup != nullptr) {
    INTR_RETURN_IF_ERROR(camera.CheckStreamSettingsCompatibility(
        consumer_capture_args.camera_config.camera_settings));
  }

  const std::string base_topic =
      absl::StrCat("/assets/", camera.instance_name(), "/capture_result");
  std::unique_ptr<ConsumerStreamState> consumer_state =
      AllocateConsumerStreamState(base_topic, std::move(encoding_by_sensor_id),
                                  session.occupied_consumer_slots);
  const size_t slot_index = consumer_state->slot_index();
  absl::Cleanup release_slot_on_error =
      [&]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(session.mutex) {
        if (slot_index < session.occupied_consumer_slots.size()) {
          session.occupied_consumer_slots[slot_index] = false;
        }
      };
  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CaptureCallback publishing_callback,
      CreatePublishingCaptureCallback(pubsub_, *consumer_state));
  INTR_ASSIGN_OR_RETURN(
      ImageSourceInterface::CallbackToken callback_token,
      camera.AddCaptureCallback(
          std::move(publishing_callback),
          CaptureCallbackOptions{
              .post_processing_by_sensor_id =
                  std::move(consumer_capture_args.post_processing_by_sensor_id),
              .sensor_ids = std::move(consumer_capture_args.sensor_ids),
          }),
      _.LogError() << "Failed to add capture callback with camera");
  consumer_state->set_callback_token(std::move(callback_token));
  consumer_state->set_cleanup(
      [this, camera_handle, token = consumer_state->callback_token()]() {
        if (absl::StatusOr<GazeboCameraConnection*> cam =
                GetCameraConnection(camera_handle);
            cam.ok()) {
          (*cam)->RemoveCaptureCallback(token).IgnoreError();
        }
      });

  if (session.cleanup == nullptr) {
    CaptureArgs stream_capture_args{
        .timeout = consumer_capture_args.timeout,
        .sensor_ids = {},
        .camera_config = std::move(consumer_capture_args.camera_config),
        .post_processing_by_sensor_id = {},
    };
    INTR_ASSIGN_OR_RETURN(
        session.cleanup,
        StartCameraStream(camera, base_topic, stream_capture_args));
  }

  std::move(release_slot_on_error).Cancel();
  session.active_consumers.insert(consumer_state.get());
  if (context != nullptr) {
    session.active_contexts.insert(context);
  }
  return consumer_state;
}

grpc::Status GazeboCameraGrpcService::CaptureStream(
    grpc::ServerContext* context,
    grpc::ServerReaderWriter<
        intrinsic_proto::perception::v1::CaptureStreamResponse,
        intrinsic_proto::perception::v1::CaptureRequest>* stream) {
  intrinsic_proto::perception::v1::CaptureRequest initial_request;
  if (!stream->Read(&initial_request)) {
    LOG(WARNING) << "Failed to read initial CaptureStream request.";
    return grpc::Status::CANCELLED;
  }

  INTR_ASSIGN_OR_RETURN_GRPC(ParsedCaptureRequest parsed_request,
                             ParseGazeboCaptureRequest(initial_request),
                             _.LogError());
  WarnOnUnusedCaptureStreamFields(initial_request);

  const std::string camera_handle =
      CanonicalString(parsed_request.camera_identifier);

  INTR_ASSIGN_OR_RETURN_GRPC(GazeboCameraConnection * camera,
                             GetCameraConnection(camera_handle), _.LogError());

  // Check that the intrinsic parameters in the requested camera config
  // match the ones in the found config.
  INTR_RETURN_IF_ERROR_GRPC(VerifyIntrinsicParams(
      parsed_request.capture_args.camera_config, camera->camera_config()));

  std::shared_ptr<StreamingSession> local_streaming_session;
  {
    absl::MutexLock lock(streaming_mutex_);
    local_streaming_session = streaming_sessions_[camera_handle].lock();
    if (local_streaming_session == nullptr) {
      local_streaming_session = std::make_shared<StreamingSession>();
      streaming_sessions_[camera_handle] = local_streaming_session;
    }
  }

  // In case of errors from the server side we should close the RPC connection.
  const StopToken stop_token = local_streaming_session->stop_source.get_token();

  INTR_ASSIGN_OR_RETURN_GRPC(
      std::unique_ptr<ConsumerStreamState> consumer_state,
      RegisterStreamConsumer(*camera, std::move(parsed_request.capture_args),
                             std::move(parsed_request.encoding_by_sensor_id),
                             context, *local_streaming_session),
      _.LogError());
  absl::Cleanup teardown_consumer = [&]() {
    absl::MutexLock streaming_lock(streaming_mutex_);
    absl::MutexLock session_lock(local_streaming_session->mutex);
    local_streaming_session->active_contexts.erase(context);
    if (consumer_state != nullptr) {
      local_streaming_session->active_consumers.erase(consumer_state.get());
      const size_t slot_index = consumer_state->slot_index();
      consumer_state->RunCleanup();
      consumer_state.reset();
      if (slot_index <
          local_streaming_session->occupied_consumer_slots.size()) {
        local_streaming_session->occupied_consumer_slots[slot_index] = false;
      }
    }
    const bool all_consumers_done =
        !absl::c_any_of(local_streaming_session->occupied_consumer_slots,
                        [](bool occupied) { return occupied; });
    if (all_consumers_done) {
      if (local_streaming_session->cleanup != nullptr) {
        local_streaming_session->cleanup();
        local_streaming_session->cleanup = nullptr;
      }
      const auto it = streaming_sessions_.find(camera_handle);
      if (it != streaming_sessions_.end() &&
          it->second.lock() == local_streaming_session) {
        streaming_sessions_.erase(it);
      }
    }
  };

  intrinsic_proto::perception::v1::CaptureStreamResponse response_proto;
  response_proto.set_topic_name(consumer_state->topic_name());

  if (!stream->Write(response_proto)) {
    LOG(WARNING) << "Failed to write initial response proto.";
    return grpc::Status::CANCELLED;
  }

  intrinsic_proto::perception::v1::CaptureRequest updated_request;
  while (!stop_token.stop_requested() && stream->Read(&updated_request)) {
    INTR_ASSIGN_OR_RETURN_GRPC(ParsedCaptureRequest parsed_update,
                               ParseGazeboCaptureRequest(updated_request),
                               _.LogError());
    WarnOnUnusedCaptureStreamFields(updated_request);
    if (CanonicalString(parsed_update.camera_identifier) != camera_handle) {
      return FailedPreconditionErrorBuilderGrpc().LogError()
             << "CaptureStream() update cannot change camera identifier.";
    }
    {
      absl::MutexLock lock(local_streaming_session->mutex);
      if (stop_token.stop_requested()) {
        break;
      }
      INTR_ASSIGN_OR_RETURN_GRPC(GazeboCameraConnection * current_camera,
                                 GetCameraConnection(camera_handle),
                                 _.LogError());
      INTR_RETURN_IF_ERROR_GRPC(
          VerifyIntrinsicParams(parsed_update.capture_args.camera_config,
                                current_camera->camera_config()));
      INTR_RETURN_IF_ERROR_GRPC(
          UpdateStreamConsumer(
              *current_camera, std::move(parsed_update.capture_args),
              std::move(parsed_update.encoding_by_sensor_id), *consumer_state))
              .LogError()
          << "Failed to update capture callback args";
    }

    if (!stream->Write(response_proto)) {
      LOG(WARNING) << "Failed to write updated response proto.";
      return grpc::Status::CANCELLED;
    }
  }

  // Keep the stream alive for legacy clients that half-close their write stream
  // via WritesDone() after sending the initial CaptureRequest.
  while (!stop_token.stop_requested() && !context->IsCancelled() &&
         stream->Write(response_proto)) {
    absl::SleepFor(absl::Milliseconds(100));
  }

  LOG(INFO) << "Closing streaming session for camera '" << camera_handle
            << "'. This may not stop the streaming as another RPC may be using "
               "the same camera.";
  return grpc::Status::OK;
}

grpc::Status GazeboCameraGrpcService::ReadCameraSettingProperties(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::ReadCameraSettingPropertiesRequest*
        request,
    intrinsic_proto::perception::v1::ReadCameraSettingPropertiesResponse*
        response) {
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "ReadCameraSettingProperties() requires a camera identifier.";
  }
  const std::string camera_handle = CanonicalString(
      intrinsic_proto::perception::v1::FromProto(request->camera_identifier()));
  INTR_ASSIGN_OR_RETURN_GRPC(GazeboCameraConnection * camera,
                             GetCameraConnection(camera_handle), _.LogError());
  INTR_ASSIGN_OR_RETURN_GRPC(
      const CameraSettingProperties properties,
      camera->ReadCameraSettingProperties(request->name()), _.LogError());
  *response->mutable_properties() =
      intrinsic_proto::perception::v1::ToProto(properties);
  LOG(INFO) << "Read camera setting properties: " << response->properties();
  return grpc::Status::OK;
}

grpc::Status GazeboCameraGrpcService::ReadCameraSetting(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::ReadCameraSettingRequest* request,
    intrinsic_proto::perception::v1::ReadCameraSettingResponse* response) {
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "ReadCameraSetting() requires a camera identifier.";
  }
  const std::string camera_handle = CanonicalString(
      intrinsic_proto::perception::v1::FromProto(request->camera_identifier()));
  INTR_ASSIGN_OR_RETURN_GRPC(const GazeboCameraConnection* camera,
                             GetCameraConnection(camera_handle), _.LogError());
  INTR_ASSIGN_OR_RETURN_GRPC(const CameraSetting setting,
                             camera->ReadCameraSetting(request->name()),
                             _.LogError());
  *response->mutable_setting() =
      intrinsic_proto::perception::v1::ToProto(setting);
  LOG(INFO) << "Read camera settings: " << response->setting();
  return grpc::Status::OK;
}

grpc::Status GazeboCameraGrpcService::UpdateCameraSetting(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::UpdateCameraSettingRequest* request,
    intrinsic_proto::perception::v1::UpdateCameraSettingResponse* response) {
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "UpdateCameraSetting() requires a camera identifier.";
  }
  const std::string camera_handle = CanonicalString(
      intrinsic_proto::perception::v1::FromProto(request->camera_identifier()));

  INTR_ASSIGN_OR_RETURN_GRPC(GazeboCameraConnection * camera,
                             GetCameraConnection(camera_handle), _.LogError());
  INTR_RETURN_IF_ERROR_GRPC(
      camera->UpdateCameraSetting(
          intrinsic_proto::perception::v1::FromProto(request->setting())))
      .LogError();
  return grpc::Status::OK;
}

grpc::Status GazeboCameraGrpcService::DescribeCamera(
    grpc::ServerContext* context,
    const intrinsic_proto::perception::v1::DescribeCameraRequest* request,
    intrinsic_proto::perception::v1::DescribeCameraResponse* response) {
  if (!request->has_camera_identifier()) {
    return InvalidArgumentErrorBuilderGrpc()
           << "DescribeCamera() requires a camera identifier.";
  }
  const std::string camera_handle = CanonicalString(
      intrinsic_proto::perception::v1::FromProto(request->camera_identifier()));
  INTR_ASSIGN_OR_RETURN_GRPC(const GazeboCameraConnection* camera,
                             GetCameraConnection(camera_handle), _.LogError());
  *response = camera->camera_description();
  return grpc::Status::OK;
}

absl::Status GazeboCameraGrpcService::RegisterCamera(
    GazeboCameraConnection* camera) {
  absl::MutexLock lock(mutex_);
  LOG(INFO) << "Registering Gazebo camera with identifier:\n"
            << camera->camera_config().identifier();
  if (!camera->camera_config().has_identifier()) {
    return absl::InvalidArgumentError(
        "Cannot register camera on Gazebo server without a camera identifier.");
  }
  INTR_RETURN_IF_ERROR(assets::ValidateName(camera->instance_name()));
  const auto& camera_handle = camera->camera_handle();
  if (cameras_.contains(camera_handle)) {
    return absl::InvalidArgumentError(
        "A camera with the provided identifier has already been registered. "
        "Verify that the same camera (with the same identifier) is not being "
        "added twice in the simulation.");
  }
  cameras_[camera_handle] = camera;
  camera->SetUnregisterFunction(
      absl::bind_front(&GazeboCameraGrpcService::UnRegisterCamera, this));
  return absl::OkStatus();
}

absl::Status GazeboCameraGrpcService::UnRegisterCamera(
    absl::string_view camera_handle) {
  {
    // If we were streaming we should stop the stream and the waiting RPCs
    // during a reset.
    absl::MutexLock lock(streaming_mutex_);
    std::shared_ptr<StreamingSession> session;
    if (const auto it = streaming_sessions_.find(camera_handle);
        it != streaming_sessions_.end()) {
      session = it->second.lock();
      streaming_sessions_.erase(it);
    }
    if (session != nullptr) {
      // Notify RPCs that they should close (unblocking any active bidirectional
      // `stream->Read()` calls via `TryCancel()`) and remove active consumer
      // callbacks while `camera_handle` is still registered in `cameras_`.
      absl::MutexLock session_lock(session->mutex);
      session->stop_source.request_stop();
      for (grpc::ServerContext* ctx : session->active_contexts) {
        ctx->TryCancel();
      }
      session->active_contexts.clear();
      for (ConsumerStreamState* consumer : session->active_consumers) {
        consumer->RunCleanup();
      }
      session->active_consumers.clear();

      // We remove the cleanup function as that will no longer be able to do the
      // right thing, and we defer the cleanup to the camera plugin destructor.
      // The destructor will call StopStream() and join the streaming thread if
      // there was one.
      session->cleanup = nullptr;
    }
  }

  absl::MutexLock lock(mutex_);
  if (cameras_.erase(camera_handle) == 0) {
    return absl::NotFoundError(
        "A camera with the provided identifier has not been found.");
  }
  return absl::OkStatus();
}

absl::StatusOr<GazeboCameraConnection*>
GazeboCameraGrpcService::GetCameraConnection(absl::string_view camera_handle) {
  absl::MutexLock lock(mutex_);
  const auto iter = cameras_.find(camera_handle);
  if (iter == cameras_.end()) {
    return intrinsic::NotFoundErrorBuilder()
           << "Couldn't find camera with handle: " << camera_handle;
  }
  return iter->second;
}

GazeboCameraGrpcService::~GazeboCameraGrpcService() {
  absl::MutexLock lock(mutex_);
  for (auto& [handle, camera] : cameras_) {
    camera->SetUnregisterFunction(GazeboCameraConnection::UnregisterFunction());
  }
}

}  // namespace perception
}  // namespace intrinsic
