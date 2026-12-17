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

#ifndef INTRINSIC_PERCEPTION_CAMERAS_SERVICES_V1_CAMERA_SERVICE_IMPL_H_
#define INTRINSIC_PERCEPTION_CAMERAS_SERVICES_V1_CAMERA_SERVICE_IMPL_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/base/thread_annotations.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "grpcpp/support/sync_stream.h"
#include "intrinsic/perception/cameras/camera.h"
#include "intrinsic/perception/cameras/camera_identifier.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/cameras/services/v1/camera_service_utils.h"
#include "intrinsic/perception/core/encoding.h"
#include "intrinsic/perception/core/single_thread_executor.h"
#include "intrinsic/perception/proto/v1/camera_service.grpc.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.pb.h"
#include "intrinsic/platform/pubsub/pubsub.h"

namespace intrinsic::perception {

// Registers instruments and eagerly initializes metrics. Must be called in
// main() after intrinsic::OpenCensusPlugin is constructed.
void RegisterCameraServiceMetrics();

class CameraServiceImpl final
    : public intrinsic_proto::perception::v1::CameraService::Service {
 public:
  explicit CameraServiceImpl(
      absl_nonnull std::shared_ptr<CameraManager> camera_manager =
          std::make_shared<CameraManager>(),
      std::string_view streaming_topic_name = {});

  grpc::Status ListAvailableCameras(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::
          ListAvailableCamerasRequest* absl_nonnull request,
      intrinsic_proto::perception::v1::
          ListAvailableCamerasResponse* absl_nonnull response) override;

  grpc::Status DescribeCamera(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::DescribeCameraRequest* absl_nonnull
          request,
      intrinsic_proto::perception::v1::DescribeCameraResponse* absl_nonnull
          response) override;

  grpc::Status Capture(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::CaptureRequest* absl_nonnull
          request,
      intrinsic_proto::perception::v1::CaptureResponse* absl_nonnull response)
      override;

  grpc::Status CaptureStream(
      grpc::ServerContext* absl_nonnull context,
      grpc::ServerReaderWriter<
          intrinsic_proto::perception::v1::CaptureStreamResponse,
          intrinsic_proto::perception::v1::CaptureRequest>* absl_nonnull stream)
      override;

  grpc::Status ReadCameraSettingAccess(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::
          ReadCameraSettingAccessRequest* absl_nonnull request,
      intrinsic_proto::perception::v1::
          ReadCameraSettingAccessResponse* absl_nonnull response) override;

  grpc::Status ReadCameraSettingProperties(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::
          ReadCameraSettingPropertiesRequest* absl_nonnull request,
      intrinsic_proto::perception::v1::
          ReadCameraSettingPropertiesResponse* absl_nonnull response) override;

  grpc::Status ReadCameraSetting(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::
          ReadCameraSettingRequest* absl_nonnull request,
      intrinsic_proto::perception::v1::ReadCameraSettingResponse* absl_nonnull
          response) override;

  grpc::Status UpdateCameraSetting(
      grpc::ServerContext* absl_nonnull context,
      const intrinsic_proto::perception::v1::
          UpdateCameraSettingRequest* absl_nonnull request,
      intrinsic_proto::perception::v1::UpdateCameraSettingResponse* absl_nonnull
          response) override;

 private:
  struct StreamingSession {
    CameraIdentifier camera_identifier;
    std::shared_ptr<ConcurrentCamera> camera;
    std::vector<bool> occupied_consumer_slots;
    std::function<void()> cleanup;

    ~StreamingSession() {
      if (cleanup) {
        cleanup();
      }
    }
  };

  // Registers session-level metrics and debug callbacks, starts the hardware
  // stream on `session.camera` with `stream_capture_args`, and returns a
  // cleanup closure that stops the stream and removes the session callbacks.
  absl::StatusOr<std::function<void()>> StartCameraStream(
      const StreamingSession& session, const CaptureArgs& stream_capture_args)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(streaming_mutex_);

  // Registers or attaches a consumer for `camera_identifier`, allocating or
  // reusing a topic name and starting the underlying hardware stream if not
  // already running. Returns `FailedPreconditionError` if another camera is
  // currently streaming or if `consumer_capture_args.camera_config` has
  // `camera_settings` incompatible with the active stream.
  absl::StatusOr<std::unique_ptr<ConsumerStreamState>> RegisterStreamConsumer(
      const CameraIdentifier& camera_identifier,
      const std::shared_ptr<ConcurrentCamera>& camera,
      CaptureArgs consumer_capture_args,
      EncodingBySensorId encoding_by_sensor_id)
      ABSL_LOCKS_EXCLUDED(streaming_mutex_);

  const absl_nonnull std::shared_ptr<CameraManager> camera_manager_;
  const std::string streaming_topic_name_;
  const PubSub pubsub_;
  const SingleThreadExecutor executor_;

  absl::Mutex streaming_mutex_;
  std::optional<StreamingSession> streaming_session_
      ABSL_GUARDED_BY(streaming_mutex_);
};

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_CAMERAS_SERVICES_V1_CAMERA_SERVICE_IMPL_H_
