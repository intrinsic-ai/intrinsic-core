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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/strict_protocol_stream_motion_client.h"

#include <gmock/gmock.h>

#include <memory>
#include <optional>

#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/notification.h"
#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "internal/testing.h"
#include "intrinsic/icon/hal/proto/hardware_module_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/mock_stream_motion_server.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/math/units.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "intrinsic/util/thread/thread.h"

namespace fanuc::stream_motion {
namespace {

// Tolerance for testing for equality. We can't use EXPECT_EQ due to rounding
// errors when converting from degrees to rad.
static constexpr double kSmallTolerance{1e-5};
// Address for localhost.
static constexpr absl::string_view kLocalhostAddress{"127.0.0.1"};
// Timeout for reading current command position.
static constexpr absl::Duration kReadCurrentCommandPositionTimeout =
    absl::Seconds(5);

class FanucStrictProtocolStreamMotionClientTest : public ::testing::Test {
 public:
  void SetUp() override {
    timeout_ = absl::Seconds(1);
    port_ = tsl::net::PickUnusedPortOrDie();
    server_mock_ = std::make_unique<MockStreamMotionServer>(
        kLocalhostAddress, port_, absl::Seconds(1));
    ASSERT_OK(server_mock_->Connect());
    ASSERT_OK_AND_ASSIGN(client_,
                         StrictProtocolStreamMotionClient::Create(
                             std::string(kLocalhostAddress), port_, timeout_));
    mock_thread_ = intrinsic::Thread(
        [this](intrinsic::StopToken stop) { ServerLoop(stop); });
  }

  void TearDown() override {
    if (mock_thread_.joinable()) {
      mock_thread_.request_stop();
      mock_thread_.join();
    }
  }

  void ServerLoop(intrinsic::StopToken& stop) {
    while (!stop.stop_requested()) {
      const auto status{server_mock_->HandleRequest()};
      // Ignore timeout errors.
      EXPECT_THAT(status,
                  ::testing::AnyOf(absl_testing::IsOk(),
                                   absl_testing::StatusIs(
                                       absl::StatusCode::kDeadlineExceeded)));
    }
  }

  absl::Duration timeout_;
  int port_;
  std::unique_ptr<MockStreamMotionServer> server_mock_;
  std::unique_ptr<StrictProtocolStreamMotionClient> client_;
  intrinsic::Thread mock_thread_;
};

TEST_F(FanucStrictProtocolStreamMotionClientTest, StartCommunication) {
  EXPECT_CALL(*server_mock_, HandleStrictStatusOutputStart)
      .WillOnce(::testing::Invoke([this]() -> absl::Status {
        StrictStatusPacket status_packet;
        return server_mock_->server_.SendPacket(status_packet);
      }));
  INTRINSIC_RT_EXPECT_OK(client_->StartCommunication());
  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_EXPECT_OK(client_->ReadStatus(/*read_ios=*/false,
                                             /*check_for_stale_data=*/false,
                                             receive_time));
}

TEST_F(FanucStrictProtocolStreamMotionClientTest, WriteCommandAndReadStatus) {
  GeneralizedCommand command;
  command.is_last_command = false;
  command.do_motion_control = true;
  command.command[0] = intrinsic::DegToRad(10.0);
  command.command[1] = intrinsic::DegToRad(20.0);
  command.command[2] = intrinsic::DegToRad(30.0);
  command.command[3] = intrinsic::DegToRad(40.0);
  command.command[4] = intrinsic::DegToRad(50.0);
  command.command[5] = intrinsic::DegToRad(60.0);

  StrictStatusPacket status;
  status.joint_angles[0] = 15.0;
  status.joint_angles[1] = 25.0;
  // Joints 2 and 3 are coupled for strict protocol.
  status.joint_angles[2] = 10.0;
  status.joint_angles[3] = 45.0;
  status.joint_angles[4] = 55.0;
  status.joint_angles[5] = 65.0;
  status.motor_current_values[0] = 1.1f;
  status.motor_current_values[1] = 2.2f;
  status.motor_current_values[2] = 3.3f;
  status.motor_current_values[3] = 4.4f;
  status.motor_current_values[4] = 5.5f;
  status.motor_current_values[5] = 6.6f;

  EXPECT_CALL(*server_mock_, HandleStrictCommandDoublePrecision)
      .WillOnce(::testing::Invoke(
          [this, &status](const StrictCommandDoublePrecisionPacket& packet)
              -> absl::Status {
            EXPECT_NEAR(packet.command[0].Load(), 10.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[1].Load(), 20.0, kSmallTolerance);
            // Joints 2 and 3 are coupled for strict protocol.
            EXPECT_NEAR(packet.command[2].Load(), 10.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[3].Load(), 40.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[4].Load(), 50.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[5].Load(), 60.0, kSmallTolerance);
            // Extended axes.
            EXPECT_NEAR(packet.command[6].Load(), 0.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[7].Load(), 0.0, kSmallTolerance);
            EXPECT_NEAR(packet.command[8].Load(), 0.0, kSmallTolerance);
            return server_mock_->server_.SendPacket(status);
          }));
  INTRINSIC_RT_EXPECT_OK(client_->WriteCommand(command));
  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      const auto status_received,
      client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                          receive_time));

  EXPECT_NEAR(status_received.joint_angles[0], intrinsic::DegToRad(15.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.joint_angles[1], intrinsic::DegToRad(25.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.joint_angles[2], intrinsic::DegToRad(35.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.joint_angles[3], intrinsic::DegToRad(45.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.joint_angles[4], intrinsic::DegToRad(55.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.joint_angles[5], intrinsic::DegToRad(65.0),
              kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[0], 1.1f, kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[1], 2.2f, kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[2], 3.3f, kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[3], 4.4f, kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[4], 5.5f, kSmallTolerance);
  EXPECT_NEAR(status_received.motor_current_values[5], 6.6f, kSmallTolerance);
}

TEST_F(FanucStrictProtocolStreamMotionClientTest, ReadStatusTimesOut) {
  EXPECT_CALL(*server_mock_, HandleStrictCommandDoublePrecision)
      .WillOnce(::testing::Return(absl::OkStatus()));
  GeneralizedCommand command;
  INTRINSIC_RT_EXPECT_OK(client_->WriteCommand(command));
  std::optional<absl::Time> receive_time;
  EXPECT_THAT(
      client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                          receive_time),
      intrinsic::icon::RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
}

TEST_F(FanucStrictProtocolStreamMotionClientTest,
       WriteCommandAndReadStatusWithCurrentCommandPositionRequest) {
  EXPECT_CALL(*server_mock_, HandleCurrentCommandPosition)
      .WillOnce(::testing::Invoke(
          [this](const CurrentCommandPositionRequestPacket& request)
              -> absl::Status {
            CurrentCommandPositionResponsePacket response;
            response.joint_angles[0] = 15.0;
            response.joint_angles[1] = 25.0;
            // Joint angles for current command position are coupled.
            response.joint_angles[2] = 10.0;
            response.joint_angles[3] = 45.0;
            response.joint_angles[4] = 55.0;
            response.joint_angles[5] = 65.0;
            return server_mock_->server_.SendPacket(response);
          }));

  EXPECT_CALL(*server_mock_, HandleStrictCommandDoublePrecision)
      .WillOnce(::testing::Invoke(
          [this](const StrictCommandDoublePrecisionPacket& packet)
              -> absl::Status {
            StrictStatusPacket status_packet;
            return server_mock_->server_.SendPacket(status_packet);
          }));

  absl::Notification read_thread_started;
  [[maybe_unused]] const auto current_command_position_thread{
      intrinsic::Thread([this, &read_thread_started]() {
        read_thread_started.Notify();
        INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
            const auto current_command_position,
            client_->ReadCurrentCommandPosition(
                kReadCurrentCommandPositionTimeout));
        EXPECT_NEAR(current_command_position.joint_angles[0],
                    intrinsic::DegToRad(15.0), kSmallTolerance);
        EXPECT_NEAR(current_command_position.joint_angles[1],
                    intrinsic::DegToRad(25.0), kSmallTolerance);
        EXPECT_NEAR(current_command_position.joint_angles[2],
                    intrinsic::DegToRad(35.0), kSmallTolerance);
        EXPECT_NEAR(current_command_position.joint_angles[3],
                    intrinsic::DegToRad(45.0), kSmallTolerance);
        EXPECT_NEAR(current_command_position.joint_angles[4],
                    intrinsic::DegToRad(55.0), kSmallTolerance);
        EXPECT_NEAR(current_command_position.joint_angles[5],
                    intrinsic::DegToRad(65.0), kSmallTolerance);
      })};

  read_thread_started.WaitForNotification();
  absl::SleepFor(absl::Seconds(0.5));
  GeneralizedCommand command;
  INTRINSIC_RT_EXPECT_OK(client_->WriteCommand(command));
  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_EXPECT_OK(client_->ReadStatus(/*read_ios=*/false,
                                             /*check_for_stale_data=*/false,
                                             receive_time));

  // For a repeated call we expect a timeout as no commanded position should be
  // available.
  EXPECT_CALL(*server_mock_, HandleCurrentCommandPosition)
      .Times(1)
      .WillOnce(::testing::Return(absl::OkStatus()));
  EXPECT_THAT(
      client_->ReadCurrentCommandPosition(kReadCurrentCommandPositionTimeout),
      intrinsic::icon::RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
}

TEST_F(FanucStrictProtocolStreamMotionClientTest, CreateAdioManager) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      intrinsic::ParseTextProtoOrDie(R"pb(
        name: "fanuc_hardware_module_with_strict_protocol_stream_motion_client"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config;
  ASSERT_OK_AND_ASSIGN(auto adio_manager,
                       client_->CreateAdioManager(
                           registry, config,
                           AdioCycleConfig{.cycle_duration = absl::Seconds(1),
                                           .buffer_size = 1}));
  EXPECT_NE(adio_manager, nullptr);
}

}  // namespace
}  // namespace fanuc::stream_motion
