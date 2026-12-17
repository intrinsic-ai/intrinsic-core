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

#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_service.h"

#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/cleanup/cleanup.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/server_callback.h"
#include "grpcpp/support/status.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/log_report.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc {

constexpr absl::string_view kAutomatedSetupDoneFaultString =
    "Automated setup applied. Please reboot the FANUC control box and remove "
    "the auto setup configuration.";

FanucVerificationAndSetupService::FanucVerificationAndSetupService(
    std::unique_ptr<fanuc::FanucVerificationAndSetupManagerInterface>&&
        verification_and_setup_manager,
    intrinsic::icon::RobotControlBoxSetupStateMachine&
        robot_control_box_setup_state_machine)
    : verification_and_setup_manager_(
          std::move(verification_and_setup_manager)),
      robot_control_box_setup_state_machine_(
          robot_control_box_setup_state_machine) {}

grpc::ServerUnaryReactor*
FanucVerificationAndSetupService::GetHardwareModuleType(
    grpc::CallbackServerContext* context,
    const google::protobuf::Empty* request,
    intrinsic_proto::icon::GetHardwareModuleTypeResponse* response) {
  response->set_hardware_module_type(
      intrinsic_proto::icon::HardwareModuleType::HARDWARE_MODULE_TYPE_FANUC);
  auto* reactor = context->DefaultReactor();
  reactor->Finish(grpc::Status::OK);
  return reactor;
}

grpc::ServerUnaryReactor*
FanucVerificationAndSetupService::GetRobotControlBoxUptime(
    grpc::CallbackServerContext* context,
    const google::protobuf::Empty* request,
    intrinsic_proto::icon::GetRobotControlBoxUptimeResponse* response) {
  LOG(INFO) << "Robot control box uptime request received.";
  auto* reactor = context->DefaultReactor();
  const auto status_or_uptime =
      verification_and_setup_manager_->GetRobotControlBoxUptime();
  if (!status_or_uptime.ok()) {
    reactor->Finish(intrinsic::ToGrpcStatus(status_or_uptime.status()));
    return reactor;
  }
  const auto status = intrinsic::FromAbslDuration(*status_or_uptime,
                                                  response->mutable_uptime());
  if (!status.ok()) {
    LOG(ERROR) << "Failed to convert uptime to proto duration: " << status;
    const grpc::Status status{grpc::StatusCode::INTERNAL,
                              "Failed to convert uptime to proto duration."};
    reactor->Finish(status);
    return reactor;
  }
  reactor->Finish(grpc::Status::OK);
  return reactor;
}

grpc::ServerUnaryReactor* FanucVerificationAndSetupService::Verify(
    grpc::CallbackServerContext* context,
    const intrinsic_proto::icon::VerifyRequest* request,
    intrinsic_proto::icon::VerifyResponse* response) {
  LOG(INFO) << "Robot control box verification request received.";
  auto* reactor = context->DefaultReactor();

  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      disabled_features = {};
  if (!request->has_fanuc()) {
    const grpc::Status status{
        grpc::StatusCode::INVALID_ARGUMENT,
        "Can only process requests for the Fanuc robot control box!"};
    reactor->Finish(status);
    return reactor;
  }
  absl::c_transform(
      request->fanuc().disabled_features(),
      std::back_inserter(disabled_features), [](const auto& feature) {
        return static_cast< ::intrinsic_proto::icon::
                                FanucConfig_VerificationAndSetupConfig_Feature>(
            feature);
      });

  if (!robot_control_box_setup_state_machine_.TransitionTo(
          intrinsic::icon::RobotControlBoxSetupStateMachine::State::
              ROBOT_CONTROL_BOX_SETUP)) {
    LOG(ERROR) << "Robot control box verification request failed: Resource "
                  "is busy.";
    const grpc::Status status{grpc::StatusCode::RESOURCE_EXHAUSTED,
                              "Resource is busy, please try again later!"};
    reactor->Finish(status);
    return reactor;
  }
  auto cleanup = absl::MakeCleanup([&] {
    if (!robot_control_box_setup_state_machine_.TransitionTo(
            intrinsic::icon::RobotControlBoxSetupStateMachine::State::IDLE)) {
      LOG(ERROR) << "Failed to switch motion state machine to idle state!";
    }
  });
  // Errors are ignored here as they are already logged in the response.
  VerifyImpl(disabled_features, response).IgnoreError();
  reactor->Finish(grpc::Status::OK);

  return reactor;
}

grpc::ServerUnaryReactor* FanucVerificationAndSetupService::Setup(
    grpc::CallbackServerContext* context,
    const intrinsic_proto::icon::SetupRequest* request,
    intrinsic_proto::icon::SetupResponse* response) {
  LOG(INFO) << "Robot control box setup request received.";
  auto* reactor = context->DefaultReactor();

  if (!request->has_fanuc()) {
    const grpc::Status status{
        grpc::StatusCode::INVALID_ARGUMENT,
        "Can only process requests for the Fanuc robot control box!"};
    reactor->Finish(status);
    return reactor;
  }
  if (!robot_control_box_setup_state_machine_.TransitionTo(
          intrinsic::icon::RobotControlBoxSetupStateMachine::State::
              ROBOT_CONTROL_BOX_SETUP)) {
    LOG(ERROR) << "Robot control box setup request failed: Resource is busy.";
    const grpc::Status status{grpc::StatusCode::RESOURCE_EXHAUSTED,
                              "Resource is busy, please try again later!"};
    reactor->Finish(status);
    return reactor;
  }
  absl::Cleanup cleanup = absl::MakeCleanup([&] {
    if (!robot_control_box_setup_state_machine_.TransitionTo(
            intrinsic::icon::RobotControlBoxSetupStateMachine::State::IDLE)) {
      LOG(ERROR) << "Failed to switch motion state machine to idle state!";
    }
  });
  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      disabled_features = {};
  absl::c_transform(
      request->fanuc().disabled_features(),
      std::back_inserter(disabled_features), [](const auto& feature) {
        return static_cast< ::intrinsic_proto::icon::
                                FanucConfig_VerificationAndSetupConfig_Feature>(
            feature);
      });
  // Errors are ignored here as they are already logged in the response.
  SetupImpl(disabled_features, response).IgnoreError();
  reactor->Finish(grpc::Status::OK);
  return reactor;
}

absl::Status FanucVerificationAndSetupService::VerifyAndSetup(
    ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Mode mode,
    const absl::Span<const ::intrinsic_proto::icon::
                         FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features) {
  LOG(INFO) << "Robot control box verification and setup request received.";
  if (!robot_control_box_setup_state_machine_.TransitionTo(
          intrinsic::icon::RobotControlBoxSetupStateMachine::State::
              ROBOT_CONTROL_BOX_SETUP)) {
    return absl::FailedPreconditionError(
        "Failed to run verification and setup. Resource is busy.");
  }
  auto cleanup = absl::MakeCleanup([&] {
    if (!robot_control_box_setup_state_machine_.TransitionTo(
            intrinsic::icon::RobotControlBoxSetupStateMachine::State::IDLE)) {
      LOG(ERROR) << "Failed to switch motion state machine to idle state!";
    }
  });
  switch (mode) {
    case intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
        VERIFY_AND_FAULT: {
      return VerifyImpl(disabled_features);
    }
    case intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
        VERIFY_AND_LOG: {
      VerifyImpl(disabled_features).IgnoreError();
      return absl::OkStatus();
    }
    case intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
        AUTOMATED_SETUP: {
      // Call verify to log the previous state. This is helpful to recover
      // the previous state if the setup fails.
      VerifyImpl(disabled_features).IgnoreError();
      INTR_RETURN_IF_ERROR(SetupImpl(disabled_features));
      INTR_RETURN_IF_ERROR(VerifyImpl(disabled_features));
      return absl::FailedPreconditionError(kAutomatedSetupDoneFaultString);
    }
    default:
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported verification and setup mode: ", mode));
  }
}

absl::Status FanucVerificationAndSetupService::VerifyImpl(
    absl::Span<const ::intrinsic_proto::icon::
                   FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features,
    intrinsic_proto::icon::VerifyResponse* response) {
  INTR_RET_CHECK_NE(verification_and_setup_manager_, nullptr);
  const auto status_or_log{
      verification_and_setup_manager_->Verify(disabled_features)};
  LOG(INFO) << "Robot control box verification completed with status: "
            << status_or_log.status();
  if (!status_or_log.ok()) {
    if (response != nullptr) {
      response->set_success(false);
      auto error_msg = response->add_log_messages();
      error_msg->set_message(status_or_log.status().message());
      error_msg->set_severity(::intrinsic_proto::icon::SetupLogMessage::ERROR);
    }
    return status_or_log.status();
  }
  if (response != nullptr) {
    const auto& log_messages = status_or_log->GetLogMessages();
    *response->mutable_log_messages() = {log_messages.begin(),
                                         log_messages.end()};
  }
  if (status_or_log->HasErrors()) {
    if (response != nullptr) {
      response->set_success(false);
    }
    return absl::FailedPreconditionError(
        "Configuration errors found! Please check the robot control box setup "
        "UI for details.");
  }
  if (response != nullptr) {
    response->set_success(true);
  }
  return absl::OkStatus();
}

absl::Status FanucVerificationAndSetupService::SetupImpl(
    absl::Span<const ::intrinsic_proto::icon::
                   FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features,
    intrinsic_proto::icon::SetupResponse* response) {
  INTR_RET_CHECK_NE(verification_and_setup_manager_, nullptr);
  const auto status_or_log{
      verification_and_setup_manager_->Setup(disabled_features)};
  LOG(INFO) << "Robot control box setup completed with status: "
            << status_or_log.status();
  if (!status_or_log.ok()) {
    if (response != nullptr) {
      response->set_success(false);
      auto error_msg = response->add_log_messages();
      error_msg->set_message(status_or_log.status().message());
      error_msg->set_severity(::intrinsic_proto::icon::SetupLogMessage::ERROR);
    }
    return status_or_log.status();
  }
  if (response != nullptr) {
    const auto& log_messages = status_or_log->GetLogMessages();
    *response->mutable_log_messages() = {log_messages.begin(),
                                         log_messages.end()};
  }
  if (status_or_log->HasErrors()) {
    if (response != nullptr) {
      response->set_success(false);
    }
    return absl::FailedPreconditionError(
        "Setup failed with errors! Please check the robot control box setup UI "
        "for details.");
  }
  if (response != nullptr) {
    response->set_success(true);
  }
  return absl::OkStatus();
}

}  // namespace fanuc
