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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <utility>
#include <vector>

#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "grpcpp/client_context.h"
#include "grpcpp/server.h"
#include "grpcpp/server_builder.h"
#include "grpcpp/support/channel_arguments.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/log_report.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.grpc.pb.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"
#include "intrinsic/util/status/status_conversion_grpc.h"

namespace fanuc {

// Peer class to access the underlying verification and setup manager for
// testing.
class FanucVerificationAndSetupServicePeer {
 public:
  FanucVerificationAndSetupServicePeer() = delete;
  FanucVerificationAndSetupServicePeer(
      FanucVerificationAndSetupServicePeer const&) = delete;
  FanucVerificationAndSetupServicePeer& operator=(
      FanucVerificationAndSetupServicePeer const&) = delete;
  FanucVerificationAndSetupServicePeer(FanucVerificationAndSetupServicePeer&&) =
      delete;
  FanucVerificationAndSetupServicePeer& operator=(
      FanucVerificationAndSetupServicePeer&&) = delete;

  // Expose the underlying verification and setup manager for testing.
  static ::fanuc::FanucVerificationAndSetupManagerInterface*
  GetVerificationAndSetupManager(
      std::unique_ptr<::fanuc::FanucVerificationAndSetupService>& service) {
    if (service == nullptr) {
      return nullptr;
    }
    return service->verification_and_setup_manager_.get();
  }
};

}  // namespace fanuc

namespace fanuc {
namespace {

using ::testing::AllOf;
using ::testing::AnyOf;
using ::testing::Contains;
using ::testing::Each;
using ::testing::HasSubstr;
using ::testing::Property;
using ::testing::Return;

using SetupLogMessage = ::intrinsic_proto::icon::SetupLogMessage;

class MockFanucVerificationAndSetupManager
    : public ::fanuc::FanucVerificationAndSetupManagerInterface {
 public:
  MOCK_METHOD((absl::StatusOr<absl::Duration>), GetRobotControlBoxUptime, (),
              (override));
  MOCK_METHOD(absl::StatusOr<intrinsic::icon::LogReport>, Verify,
              (absl::Span<const ::intrinsic_proto::icon::
                              FanucConfig_VerificationAndSetupConfig_Feature>
                   disabled_features),
              (override));
  MOCK_METHOD(absl::StatusOr<intrinsic::icon::LogReport>, Setup,
              (absl::Span<const ::intrinsic_proto::icon::
                              FanucConfig_VerificationAndSetupConfig_Feature>
                   disabled_features),
              (override));
};

class FanucVerificationAndSetupServiceTest : public ::testing::Test {
 public:
  FanucVerificationAndSetupServiceTest()
      : robot_control_box_setup_state_machine_() {
    grpc::ChannelArguments shared_args{};
    shared_args.SetMaxReceiveMessageSize(-1);
    shared_args.SetMaxSendMessageSize(-1);

    fanuc_verification_and_setup_service_ =
        std::make_unique<::fanuc::FanucVerificationAndSetupService>(
            std::make_unique<MockFanucVerificationAndSetupManager>(),
            robot_control_box_setup_state_machine_);
    mock_verification_and_setup_manager_ =
        dynamic_cast<MockFanucVerificationAndSetupManager*>(
            ::fanuc::FanucVerificationAndSetupServicePeer::
                GetVerificationAndSetupManager(
                    fanuc_verification_and_setup_service_));
    server_ = grpc::ServerBuilder()
                  .RegisterService(fanuc_verification_and_setup_service_.get())
                  .BuildAndStart();
    fanuc_verification_and_setup_stub_ =
        ::intrinsic_proto::icon::RobotControlBoxSetupService::NewStub(
            server_->InProcessChannel(shared_args));
  }

 protected:
  intrinsic::icon::RobotControlBoxSetupStateMachine
      robot_control_box_setup_state_machine_;
  std::unique_ptr<::fanuc::FanucVerificationAndSetupService>
      fanuc_verification_and_setup_service_;
  MockFanucVerificationAndSetupManager* mock_verification_and_setup_manager_;
  std::unique_ptr<grpc::Server> server_;
  std::unique_ptr<
      ::intrinsic_proto::icon::RobotControlBoxSetupService::StubInterface>
      fanuc_verification_and_setup_stub_;
};

TEST_F(FanucVerificationAndSetupServiceTest, GetHardwareModuleType) {
  ::grpc::ClientContext context;
  google::protobuf::Empty request;
  ::intrinsic_proto::icon::GetHardwareModuleTypeResponse response{};
  ASSERT_OK(intrinsic::ToAbslStatus(
      fanuc_verification_and_setup_stub_->GetHardwareModuleType(
          &context, request, &response)));
  EXPECT_EQ(
      response.hardware_module_type(),
      ::intrinsic_proto::icon::HardwareModuleType::HARDWARE_MODULE_TYPE_FANUC);
}

TEST_F(FanucVerificationAndSetupServiceTest, GetRobotControlBoxUptime) {
  ::grpc::ClientContext context{};
  google::protobuf::Empty request{};
  ::intrinsic_proto::icon::GetRobotControlBoxUptimeResponse response{};
  EXPECT_CALL(*mock_verification_and_setup_manager_, GetRobotControlBoxUptime)
      .WillOnce(Return(absl::Seconds(7)));
  ASSERT_OK(intrinsic::ToAbslStatus(
      fanuc_verification_and_setup_stub_->GetRobotControlBoxUptime(
          &context, request, &response)));
  EXPECT_EQ(response.uptime().seconds(), 7);
}

TEST_F(FanucVerificationAndSetupServiceTest, VerifySuccess) {
  ::grpc::ClientContext context{};
  intrinsic_proto::icon::VerifyRequest request{};
  request.mutable_fanuc()->mutable_disabled_features()->Add(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_TP_PROGRAM);

  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      expected_disabled_features = {};
  expected_disabled_features.push_back(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_TP_PROGRAM);
  intrinsic::icon::LogReport log_report{};
  log_report.LogInfo("Some info");
  log_report.LogWarning("Some warning");
  EXPECT_CALL(*mock_verification_and_setup_manager_,
              Verify(absl::MakeConstSpan(expected_disabled_features)))
      .WillOnce(Return(std::move(log_report)));
  ::intrinsic_proto::icon::VerifyResponse response{};
  EXPECT_OK(intrinsic::ToAbslStatus(fanuc_verification_and_setup_stub_->Verify(
      &context, request, &response)));
  EXPECT_TRUE(response.success());
  EXPECT_THAT(
      response.log_messages(),
      Each(AnyOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::INFO),
          Property(&SetupLogMessage::severity, SetupLogMessage::WARNING))));
}

TEST_F(FanucVerificationAndSetupServiceTest, VerifyFailure) {
  ::grpc::ClientContext context{};
  intrinsic_proto::icon::VerifyRequest request{};
  request.mutable_fanuc()->mutable_disabled_features()->Add(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_IO_MAPPINGS);

  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      expected_disabled_features = {};
  expected_disabled_features.push_back(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_IO_MAPPINGS);
  intrinsic::icon::LogReport log_report{};
  log_report.LogError("Some error");
  EXPECT_CALL(*mock_verification_and_setup_manager_,
              Verify(absl::MakeConstSpan(expected_disabled_features)))
      .WillOnce(Return(std::move(log_report)));
  ::intrinsic_proto::icon::VerifyResponse response{};
  EXPECT_OK(intrinsic::ToAbslStatus(fanuc_verification_and_setup_stub_->Verify(
      &context, request, &response)));
  EXPECT_FALSE(response.success());
  EXPECT_THAT(
      response.log_messages(),
      Contains(
          AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                Property(&SetupLogMessage::message, HasSubstr("Some error")))));
}

TEST_F(FanucVerificationAndSetupServiceTest, SetupSuccess) {
  ::grpc::ClientContext context{};
  intrinsic_proto::icon::SetupRequest request{};
  request.mutable_fanuc()->mutable_disabled_features()->Add(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_TP_PROGRAM);
  request.mutable_fanuc()->mutable_disabled_features()->Add(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          SYSTEM_VARIABLES);

  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      expected_disabled_features = {};
  expected_disabled_features.push_back(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          WRITE_TP_PROGRAM);
  expected_disabled_features.push_back(
      ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          SYSTEM_VARIABLES);
  intrinsic::icon::LogReport log_report{};
  log_report.LogInfo("Some info");
  EXPECT_CALL(*mock_verification_and_setup_manager_,
              Setup(absl::MakeConstSpan(expected_disabled_features)))
      .WillOnce(Return(std::move(log_report)));
  ::intrinsic_proto::icon::SetupResponse response{};
  EXPECT_OK(intrinsic::ToAbslStatus(
      fanuc_verification_and_setup_stub_->Setup(&context, request, &response)));
  EXPECT_TRUE(response.success());
  EXPECT_THAT(
      response.log_messages(),
      Each(AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::INFO))));
}

TEST_F(FanucVerificationAndSetupServiceTest, SetupFailure) {
  ::grpc::ClientContext context{};
  intrinsic_proto::icon::SetupRequest request{};
  request.mutable_fanuc();

  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      expected_disabled_features = {};
  intrinsic::icon::LogReport log_report{};
  log_report.LogError("Another error");
  EXPECT_CALL(*mock_verification_and_setup_manager_,
              Setup(absl::MakeConstSpan(expected_disabled_features)))
      .WillOnce(Return(std::move(log_report)));
  ::intrinsic_proto::icon::SetupResponse response{};
  EXPECT_OK(intrinsic::ToAbslStatus(
      fanuc_verification_and_setup_stub_->Setup(&context, request, &response)));
  EXPECT_FALSE(response.success());
  EXPECT_THAT(
      response.log_messages(),
      Contains(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("Another error")))));
}

}  // namespace
}  // namespace fanuc
