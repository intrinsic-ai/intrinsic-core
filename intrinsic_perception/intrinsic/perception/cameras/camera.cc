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

#include "intrinsic/perception/cameras/camera.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/base/no_destructor.h"
#include "absl/base/nullability.h"
#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/log/die_if_null.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/synchronization/notification.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "grpcpp/support/client_callback.h"
#include "grpcpp/support/time.h"
#include "intrinsic/assets/interface_utils.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/perception/cameras/camera_factory.h"
#include "intrinsic/perception/cameras/camera_identifier.h"
#include "intrinsic/perception/cameras/camera_lister.h"
#include "intrinsic/perception/cameras/camera_setting.h"
#include "intrinsic/perception/cameras/camera_setting_access.h"
#include "intrinsic/perception/cameras/camera_setting_properties.h"
#include "intrinsic/perception/cameras/capture_result.h"
#include "intrinsic/perception/cameras/image_source_interface.h"
#include "intrinsic/perception/cameras/remote_image_source.h"
#include "intrinsic/perception/cameras/sensor_information.h"
#include "intrinsic/perception/proto/v1/camera_config.pb.h"
#include "intrinsic/perception/proto/v1/camera_config_service.grpc.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.grpc.pb.h"
#include "intrinsic/perception/proto/v1/camera_service.pb.h"
#include "intrinsic/perception/proto_conversion/v1/camera_config.h"
#include "intrinsic/perception/proto_conversion/v1/camera_identifier.h"
#include "intrinsic/resources/proto/resource_handle.pb.h"
#include "intrinsic/skills/cc/skill_utils.h"
#include "intrinsic/util/grpc/connection_params.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::perception {

namespace {
constexpr char kCameraConfigEquipmentKey[] = "CameraConfig";

}  // namespace

absl::string_view CameraServiceInterfaceUri() {
  static const absl::NoDestructor<std::string> kUri(absl::StrCat(
      intrinsic::assets::kGrpcUriPrefix,
      intrinsic_proto::perception::v1::CameraService::service_full_name()));
  return *kUri;
}

absl::string_view CameraConfigServiceInterfaceUri() {
  static const absl::NoDestructor<std::string> kUri(
      absl::StrCat(intrinsic::assets::kGrpcUriPrefix,
                   intrinsic_proto::perception::v1::CameraConfigService::
                       service_full_name()));
  return *kUri;
}

absl::StatusOr<intrinsic_proto::perception::v1::CameraConfig>
UnpackCameraConfig(const google::protobuf::Any& any) {
  if (intrinsic_proto::perception::v1::CameraConfig camera_config;
      any.UnpackTo(&camera_config)) {
    return camera_config;
  }

  return intrinsic::InvalidArgumentErrorBuilder()
         << "Unpacking camera config failed. Are you using "
            "intrinsic_proto::perception::v1::CameraConfig?";
}

absl::StatusOr<intrinsic_proto::perception::v1::CameraConfig>
GetCameraConfigFromHandle(
    const intrinsic_proto::resources::ResourceHandle& handle) {
  const auto it = handle.resource_data().find(kCameraConfigEquipmentKey);
  if (it == handle.resource_data().end()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Missing required equipment parameter: ", kCameraConfigEquipmentKey,
        " in resource handle: ", handle.name()));
  }
  return UnpackCameraConfig(it->second.contents());
}

absl::StatusOr<Camera> Camera::Create(
    const CameraIdentifier& camera_identifier,
    std::optional<std::string> camera_server_address, absl::Duration timeout,
    std::optional<std::string> camera_server_instance) {
  if (camera_server_address.has_value()) {
    // Just return the remote camera. No additional configuration is required
    // since the returned camera is already configured on the server side.
    INTR_ASSIGN_OR_RETURN(
        std::unique_ptr<ImageSourceInterface> image_source_interface,
        RemoteImageSource::Create(camera_identifier,
                                  camera_server_address.value(), timeout,
                                  camera_server_instance));
    return Camera(std::move(image_source_interface));
  }
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<ImageSourceInterface> image_source_interface,
      CreateImageSource(camera_identifier));
  return Camera(std::move(image_source_interface));
}

absl::StatusOr<Camera> Camera::CreateFromHandle(
    const intrinsic_proto::resources::ResourceHandle& handle,
    absl::Duration timeout) {
  INTR_ASSIGN_OR_RETURN(
      const intrinsic_proto::perception::v1::CameraConfig camera_config,
      GetCameraConfigFromHandle(handle));
  INTR_ASSIGN_OR_RETURN(ConnectionParams connection_params,
                        skills::GetConnectionParamsFromHandle(handle));
  return Create(FromProto(camera_config.identifier()),
                connection_params.address, timeout,
                connection_params.instance_name.empty()
                    ? std::nullopt
                    : std::make_optional(connection_params.instance_name));
}

absl::StatusOr<std::vector<CameraIdentifier>> Camera::ListAvailableCameras(
    std::optional<std::string> camera_server_address, absl::Duration timeout,
    std::optional<std::string> camera_server_instance) {
  if (camera_server_address.has_value()) {
    return RemoteImageSource::ListAvailableCameras(
        camera_server_address.value(), timeout, camera_server_instance);
  }
  // We have to fully qualify here as we are mapping the static member
  // function to an internal implementation of ListAvailableCameras().
  return intrinsic::perception::ListAvailableCameras();
}

Camera::Camera(std::unique_ptr<ImageSourceInterface> image_source_interface)
    : image_source_interface_(std::move(image_source_interface)) {}

absl::StatusOr<DescribeCameraResponse> Camera::DescribeCamera() const {
  DescribeCameraResponse response;
  INTR_ASSIGN_OR_RETURN(response.sensors,
                        image_source_interface_->DescribeCameraSensors());
  return response;
}

absl::StatusOr<CaptureResult> Camera::Capture(const CaptureArgs& args) const {
  return image_source_interface_->Capture(args);
}

absl::StatusOr<std::optional<CaptureResult>> Camera::TryCaptureFromActiveStream(
    const CaptureArgs& args) const {
  return image_source_interface_->TryCaptureFromActiveStream(args);
}

absl::StatusOr<CameraSettingAccess> Camera::ReadCameraSettingAccess(
    absl::string_view name) const {
  return image_source_interface_->ReadCameraSettingAccess(name);
}

absl::StatusOr<CameraSettingProperties> Camera::ReadCameraSettingProperties(
    absl::string_view name) const {
  return image_source_interface_->ReadCameraSettingProperties(name);
}

absl::StatusOr<CameraSetting> Camera::ReadCameraSetting(
    absl::string_view name) const {
  return image_source_interface_->ReadCameraSetting(name);
}

absl::Status Camera::UpdateCameraSetting(const CameraSetting& camera_setting) {
  return image_source_interface_->UpdateCameraSetting(camera_setting);
}

absl::Status Camera::ApplyCameraSettings(
    absl::Span<const CameraSetting> camera_settings) {
  return image_source_interface_->ApplyCameraSettings(camera_settings);
}

absl::Status Camera::GetFaultsStatus() const {
  return image_source_interface_->GetFaultsStatus();
}

absl::Status Camera::ClearFaults() {
  return image_source_interface_->ClearFaults();
}

absl::StatusOr<ImageSourceInterface::CallbackToken> Camera::AddCaptureCallback(
    absl::AnyInvocable<absl::Status(const CaptureResult&)> callback,
    std::optional<CaptureCallbackOptions> options) {
  return image_source_interface_->AddCaptureCallback(std::move(callback),
                                                     std::move(options));
}

absl::Status Camera::UpdateCaptureCallbackOptions(
    const ImageSourceInterface::CallbackToken& token,
    CaptureCallbackOptions options) {
  return image_source_interface_->UpdateCaptureCallbackOptions(
      token, std::move(options));
}

absl::Status Camera::CheckStreamSettingsCompatibility(
    absl::Span<const CameraSetting> settings) const {
  return image_source_interface_->CheckStreamSettingsCompatibility(settings);
}

absl::Status Camera::RemoveCaptureCallback(
    ImageSourceInterface::CallbackToken token) {
  return image_source_interface_->RemoveCaptureCallback(token);
}

absl::Status Camera::StartStream(const CaptureArgs& params) {
  return image_source_interface_->StartStream(params);
}

absl::Status Camera::StopStream() {
  return image_source_interface_->StopStream();
}

ConcurrentCamera::ConcurrentCamera(std::unique_ptr<Camera> absl_nonnull camera)
    : camera_(ABSL_DIE_IF_NULL(std::move(camera))) {}

absl::StatusOr<std::shared_ptr<ConcurrentCamera>> ConcurrentCamera::Create(
    const CameraIdentifier& identifier) {
  INTR_ASSIGN_OR_RETURN(Camera camera, Camera::Create(identifier));
  return std::shared_ptr<ConcurrentCamera>(
      new ConcurrentCamera(std::make_unique<Camera>(std::move(camera))));
}

void ConcurrentCamera::SetDisabled(bool disabled) {
  const absl::MutexLock lock(mutex_);
  is_disabled_ = disabled;
}

bool ConcurrentCamera::IsDisabled() const {
  const absl::MutexLock lock(mutex_);
  return is_disabled_;
}

absl::StatusOr<ActiveCameraConfig> ActiveCameraConfig::FromProto(
    const intrinsic_proto::perception::v1::CameraConfig& camera_config_proto) {
  INTR_ASSIGN_OR_RETURN(
      (auto [camera_config, camera_id]),
      intrinsic_proto::perception::v1::FromProto(camera_config_proto));
  std::optional<intrinsic_proto::assets::v1::ResolvedDependency>
      intrinsic_runtime;
  if (camera_config_proto.has_intrinsic_runtime()) {
    intrinsic_runtime = camera_config_proto.intrinsic_runtime();
  }
  return ActiveCameraConfig{
      .identifier = std::move(camera_id),
      .config = std::move(camera_config),
      .intrinsic_runtime = std::move(intrinsic_runtime),
  };
}

intrinsic_proto::perception::v1::CameraConfig ActiveCameraConfig::ToProto()
    const {
  intrinsic_proto::perception::v1::CameraConfig proto =
      intrinsic_proto::perception::v1::ToProto(config, identifier);
  if (intrinsic_runtime.has_value()) {
    *proto.mutable_intrinsic_runtime() = *intrinsic_runtime;
  }
  return proto;
}

CameraManager::CameraManager(const ActiveCameraConfig& active_camera)
    : active_camera_config_(active_camera) {}

absl::StatusOr<ActiveCameraConfig> CameraManager::GetActiveCameraConfig()
    const {
  const absl::MutexLock lock(mutex_);
  if (!active_camera_config_.has_value()) {
    return absl::FailedPreconditionError("No active camera set.");
  }
  return *active_camera_config_;
}

absl::StatusOr<std::shared_ptr<ConcurrentCamera>>
CameraManager::GetActiveCamera() {
  INTR_ASSIGN_OR_RETURN(const ActiveCameraConfig active_camera_config,
                        GetActiveCameraConfig());
  return Get(active_camera_config.identifier);
}

absl::StatusOr<std::shared_ptr<ConcurrentCamera>> CameraManager::Get(
    const CameraIdentifier& identifier) {
  if (identifier == CameraIdentifier()) {
    return absl::FailedPreconditionError("No valid camera identifier.");
  }

  auto find_cached =
      [&]() ABSL_LOCKS_EXCLUDED(mutex_) -> std::shared_ptr<ConcurrentCamera> {
    const absl::MutexLock lock(mutex_);
    if (auto it = camera_by_id_.find(identifier); it != camera_by_id_.end()) {
      return it->second.lock();
    }
    return nullptr;
  };

  // Fast path: only lock `mutex_` to check `camera_by_id_` so that lookups for
  // already-cached cameras (as well as `GetActiveCameraConfig()` and
  // `SetActiveCamera()`) do not wait on `creation_mutex_` while a slow
  // `ConcurrentCamera::Create()` is in flight.
  if (std::shared_ptr<ConcurrentCamera> camera = find_cached();
      camera != nullptr) {
    return camera;
  }

  // `creation_mutex_` serializes `ConcurrentCamera::Create()` calls without
  // holding `mutex_` during slow hardware discovery. Once `creation_mutex_` is
  // acquired, `find_cached()` still locks `mutex_` (nested under
  // `creation_mutex_`) to safely read `camera_by_id_` in case another thread
  // created and inserted this camera while we waited for `creation_mutex_`.
  const absl::MutexLock creation_lock(creation_mutex_);
  if (std::shared_ptr<ConcurrentCamera> camera = find_cached();
      camera != nullptr) {
    return camera;
  }

  INTR_ASSIGN_OR_RETURN(std::shared_ptr<ConcurrentCamera> camera,
                        ConcurrentCamera::Create(identifier));
  std::vector<CameraSetting> initial_settings;
  {
    const absl::MutexLock lock(mutex_);
    if (active_camera_config_.has_value() &&
        identifier == active_camera_config_->identifier) {
      initial_settings = active_camera_config_->config.camera_settings;
    }
  }
  if (!initial_settings.empty()) {
    if (absl::Status status =
            camera->Call(&Camera::ApplyCameraSettings, initial_settings);
        !status.ok()) {
      LOG(WARNING) << "Failed to apply initial camera settings for "
                   << identifier << ": " << status;
    }
  }
  const absl::MutexLock lock(mutex_);
  camera_by_id_[identifier] = camera;
  if (active_camera_config_.has_value() &&
      identifier == active_camera_config_->identifier) {
    active_concurrent_camera_ = camera;
  }
  return camera;
}

void CameraManager::SetActiveCamera(const ActiveCameraConfig& active_camera) {
  absl::ReleasableMutexLock lock(mutex_);
  if (active_camera_config_.has_value() &&
      active_camera_config_->identifier == active_camera.identifier) {
    *active_camera_config_ = active_camera;
    return;
  }
  std::shared_ptr<ConcurrentCamera> old_active_camera =
      std::move(active_concurrent_camera_);
  active_camera_config_ = active_camera;
  // If a caller currently holds an open instance for the new active camera,
  // retain it immediately so the connection stays open.
  if (auto it = camera_by_id_.find(active_camera.identifier);
      it != camera_by_id_.end()) {
    active_concurrent_camera_ = it->second.lock();
  }
  // Release `mutex_` before `old_active_camera` is destroyed so closing the
  // old hardware connection does not happen under lock.
  lock.Release();
}

absl::StatusOr<std::shared_ptr<Channel>> GrpcCamera::GetChannel(
    const ConnectionParams& connection_params) const {
  return channel_cache_.Get(connection_params);
}

absl::StatusOr<intrinsic_proto::perception::v1::CameraConfig>
GrpcCamera::GetCameraConfig(const ConnectionParams& connection_params,
                            std::optional<absl::Duration> rpc_timeout) const {
  INTR_ASSIGN_OR_RETURN(std::shared_ptr<Channel> channel,
                        channel_cache_.Get(connection_params));
  std::unique_ptr<intrinsic_proto::perception::v1::CameraConfigService::Stub>
      stub = intrinsic_proto::perception::v1::CameraConfigService::NewStub(
          channel->GetChannel());
  std::unique_ptr<grpc::ClientContext> client_context =
      channel->GetClientContextFactory()();
  if (rpc_timeout.has_value()) {
    client_context->set_deadline(::grpc::DeadlineFromDuration(*rpc_timeout));
  }
  intrinsic_proto::perception::v1::GetCameraConfigRequest request;
  intrinsic_proto::perception::v1::CameraConfig response;
  INTR_RETURN_IF_ERROR(ToAbslStatus(
      stub->GetCameraConfig(client_context.get(), request, &response)));
  return response;
}

// Custom reactor for the CaptureStream gRPC call.
class GrpcCameraStream::CaptureStreamReactor
    : public grpc::ClientBidiReactor<
          intrinsic_proto::perception::v1::CaptureRequest,
          intrinsic_proto::perception::v1::CaptureStreamResponse> {
 public:
  static std::shared_ptr<CaptureStreamReactor> Start(
      std::unique_ptr<intrinsic_proto::perception::v1::CameraService::Stub>
          stub,
      std::unique_ptr<grpc::ClientContext> context,
      const intrinsic_proto::perception::v1::CaptureRequest& request) {
    auto reactor = std::shared_ptr<CaptureStreamReactor>(
        new CaptureStreamReactor(std::move(stub), std::move(context), request));
    {
      absl::MutexLock lock(reactor->mutex_);
      // Keep the reactor alive until gRPC invokes `OnDone`, even if the caller
      // drops its handle on timeout or `GrpcCameraStream` destruction.
      reactor->self_ref_ = reactor;
    }
    reactor->stub_->async()->CaptureStream(reactor->context_.get(),
                                           reactor.get());
    reactor->StartWrite(&reactor->request_);
    reactor->StartRead(&reactor->response_);
    reactor->StartCall();
    return reactor;
  }

  ~CaptureStreamReactor() override = default;

  void OnWriteDone(bool ok) override {
    if (ok) {
      StartWritesDone();
    }
  }

  // Called when the server has sent a message on the stream.
  void OnReadDone(bool ok) override {
    if (!ok) return;
    // Only read the first response for the stream. All following messages have
    // the same content.
    {
      absl::MutexLock lock(mutex_);
      if (!initial_result_.has_value()) {
        initial_result_ = response_.topic_name();
      }
    }

    StartRead(&response_);
  }

  // Called when the stream is done.
  void OnDone(const grpc::Status& status) override {
    const absl::Status absl_status = ToAbslStatus(status);
    if (absl_status.ok()) {
      LOG(INFO) << "CaptureStream RPC succeeded.";
    } else if (absl::IsCancelled(absl_status)) {
      LOG(INFO) << "CaptureStream RPC cancelled.";
    } else {
      LOG(ERROR) << "CaptureStream RPC failed: " << absl_status;
    }
    // Release the self-reference after unlocking `mutex_` so destroying the
    // final handle never invalidates `mutex_` mid-unlock.
    std::shared_ptr<CaptureStreamReactor> self;
    {
      absl::MutexLock lock(mutex_);
      if (!initial_result_.has_value()) {
        initial_result_ = absl_status.ok()
                              ? absl::InternalError(
                                    "CaptureStream RPC closed before sending a "
                                    "stream topic.")
                              : absl_status;
      }
      done_ = true;
      self = std::move(self_ref_);
    }
  }

  // Requests asynchronous cancellation if the RPC has not finished yet.
  void RequestCancel() {
    if (!IsDone()) {
      context_->TryCancel();
    }
  }

  // Cancels the stream and waits up to `timeout` for `OnDone` to publish
  // completion. Returns `true` if the RPC finished within `timeout`.
  bool Cancel(absl::Duration timeout) {
    if (IsDone()) {
      return true;
    }
    context_->TryCancel();
    // With a non-positive budget on a still-active RPC, report timeout right
    // after initiating asynchronous cancellation instead of polling again.
    if (timeout <= absl::ZeroDuration()) {
      return false;
    }
    const auto is_done = [this]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
      return done_;
    };
    absl::MutexLock lock(mutex_);
    return mutex_.AwaitWithTimeout(absl::Condition(&is_done), timeout);
  }

  // Waits for the first response to be received or for the RPC to terminate.
  absl::StatusOr<std::string> WaitForTopicName(absl::Duration timeout) const {
    const auto has_initial_result = [this]()
                                        ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
                                          return initial_result_.has_value();
                                        };
    absl::MutexLock lock(mutex_);
    if (!mutex_.AwaitWithTimeout(absl::Condition(&has_initial_result),
                                 timeout)) {
      return absl::DeadlineExceededError(
          "Timed out waiting for first response.");
    }
    return *initial_result_;
  }

 private:
  CaptureStreamReactor(
      std::unique_ptr<intrinsic_proto::perception::v1::CameraService::Stub>
          stub,
      std::unique_ptr<grpc::ClientContext> context,
      const intrinsic_proto::perception::v1::CaptureRequest& request)
      : stub_(std::move(stub)),
        context_(std::move(context)),
        request_(request) {}

  bool IsDone() const {
    absl::MutexLock lock(mutex_);
    return done_;
  }

  std::unique_ptr<intrinsic_proto::perception::v1::CameraService::Stub> stub_;
  std::unique_ptr<grpc::ClientContext> context_;
  intrinsic_proto::perception::v1::CaptureRequest request_;
  intrinsic_proto::perception::v1::CaptureStreamResponse response_;

  mutable absl::Mutex mutex_;
  std::shared_ptr<CaptureStreamReactor> self_ref_ ABSL_GUARDED_BY(mutex_);
  std::optional<absl::StatusOr<std::string>> initial_result_
      ABSL_GUARDED_BY(mutex_);
  bool done_ ABSL_GUARDED_BY(mutex_) = false;
};

GrpcCameraStream::GrpcCameraStream(
    std::shared_ptr<CaptureStreamReactor> absl_nonnull reactor,
    std::string topic_name)
    : reactor_(std::move(reactor)), topic_name_(std::move(topic_name)) {}

GrpcCameraStream::GrpcCameraStream(GrpcCameraStream&& other) noexcept
    : reactor_(std::move(other.reactor_)),
      topic_name_(std::exchange(other.topic_name_, {})) {}

GrpcCameraStream& GrpcCameraStream::operator=(
    GrpcCameraStream&& other) noexcept {
  if (this != &other) {
    if (reactor_ != nullptr) {
      reactor_->RequestCancel();
    }
    reactor_ = std::move(other.reactor_);
    topic_name_ = std::exchange(other.topic_name_, {});
  }
  return *this;
}

GrpcCameraStream::~GrpcCameraStream() {
  if (reactor_ != nullptr) {
    reactor_->RequestCancel();
  }
}

absl::StatusOr<GrpcCameraStream> GrpcCameraStream::Start(
    const GrpcCamera& grpc_camera,
    const intrinsic_proto::perception::v1::CaptureRequest& request,
    const ConnectionParams& connection_params, absl::Duration timeout) {
  INTR_ASSIGN_OR_RETURN(std::shared_ptr<Channel> channel,
                        grpc_camera.GetChannel(connection_params));
  std::unique_ptr<grpc::ClientContext> client_context =
      channel->GetClientContextFactory()();
  // Necessary to prevent the stream from timing out. The stream stays open
  // until `Stop()` is called or this handle is destroyed.
  client_context->set_deadline(
      ::grpc::DeadlineFromDuration(absl::InfiniteDuration()));

  std::shared_ptr<CaptureStreamReactor> reactor = CaptureStreamReactor::Start(
      GrpcCamera::CameraService::NewStub(channel->GetChannel()),
      std::move(client_context), request);
  absl::StatusOr<std::string> topic_name = reactor->WaitForTopicName(timeout);
  if (!topic_name.ok()) {
    reactor->RequestCancel();
    return topic_name.status();
  }
  return GrpcCameraStream(std::move(reactor), *std::move(topic_name));
}

absl::Status GrpcCameraStream::Stop(absl::Duration timeout) {
  if (reactor_ == nullptr) {
    return absl::OkStatus();
  }
  if (!reactor_->Cancel(timeout)) {
    return absl::DeadlineExceededError(
        "Timed out waiting for stream cancellation.");
  }
  reactor_.reset();
  return absl::OkStatus();
}

}  // namespace intrinsic::perception
