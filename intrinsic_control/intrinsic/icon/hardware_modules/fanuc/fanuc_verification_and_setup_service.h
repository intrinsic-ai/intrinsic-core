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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_SERVICE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_SERVICE_H_

#include <memory>

#include "absl/status/status.h"
#include "absl/types/span.h"
#include "google/protobuf/empty.pb.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/server_callback.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.grpc.pb.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"

namespace fanuc {

/*
 * gRPC service for verifying and setting up the Fanuc controller.
 * The service is thread-safe and can be called concurrently from multiple
 * threads. The state machine is also used by the hardware module to
 * synchronize access to the verification and setup manager.
 */
class FanucVerificationAndSetupService
    : public intrinsic_proto::icon::RobotControlBoxSetupService::
          CallbackService {
 public:
  FanucVerificationAndSetupService(
      std::unique_ptr<fanuc::FanucVerificationAndSetupManagerInterface>&&
          verification_and_setup_manager,
      intrinsic::icon::RobotControlBoxSetupStateMachine&
          robot_control_box_setup_state_machine);

  FanucVerificationAndSetupService() = delete;
  FanucVerificationAndSetupService(FanucVerificationAndSetupService const&) =
      delete;
  FanucVerificationAndSetupService& operator=(
      FanucVerificationAndSetupService const&) = delete;
  FanucVerificationAndSetupService(FanucVerificationAndSetupService&&) = delete;
  FanucVerificationAndSetupService& operator=(
      FanucVerificationAndSetupService&&) = delete;

  grpc::ServerUnaryReactor* GetHardwareModuleType(
      grpc::CallbackServerContext* context,
      const google::protobuf::Empty* request,
      intrinsic_proto::icon::GetHardwareModuleTypeResponse* response) override;

  grpc::ServerUnaryReactor* GetRobotControlBoxUptime(
      grpc::CallbackServerContext* context,
      const google::protobuf::Empty* request,
      intrinsic_proto::icon::GetRobotControlBoxUptimeResponse* response)
      override;

  grpc::ServerUnaryReactor* Verify(
      grpc::CallbackServerContext* context,
      const intrinsic_proto::icon::VerifyRequest* request,
      intrinsic_proto::icon::VerifyResponse* response) override;

  grpc::ServerUnaryReactor* Setup(
      grpc::CallbackServerContext* context,
      const intrinsic_proto::icon::SetupRequest* request,
      intrinsic_proto::icon::SetupResponse* response) override;

  // Used to call verify and setup from hardware module configuration.
  absl::Status VerifyAndSetup(
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Mode mode,
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features);

 private:
  // Peer used to expose the verification and setup manager mock for testing.
  friend class FanucVerificationAndSetupServicePeer;

  // Shared underlying implementation for verification.
  absl::Status VerifyImpl(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features,
      intrinsic_proto::icon::VerifyResponse* response = nullptr);

  // Shared underlying implementation for setup.
  absl::Status SetupImpl(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features,
      intrinsic_proto::icon::SetupResponse* response = nullptr);

  std::unique_ptr<fanuc::FanucVerificationAndSetupManagerInterface>
      verification_and_setup_manager_;
  // This state machine makes sure that the robot can't be moved at the same
  // time as the verification and setup is run by the gRPC service.
  intrinsic::icon::RobotControlBoxSetupStateMachine&
      robot_control_box_setup_state_machine_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_SERVICE_H_
