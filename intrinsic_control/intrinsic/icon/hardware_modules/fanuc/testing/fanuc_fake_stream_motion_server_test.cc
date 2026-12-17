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

#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_client_factory.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fake_stream_motion_server_factory.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/production/external/tsl/net.h"

namespace fanuc {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::icon::RealtimeStatusIs;
using ::intrinsic::icon::RealtimeStatusOr;
using ::intrinsic_proto::icon::FanucConfig;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::Values;

// Local loopback IPv4 address shared by the fake server and test client.
constexpr absl::string_view kHostIp = "127.0.0.1";
// Default telemetry cycle frequency (10 ms period) for standard test cases.
constexpr double kControlFrequencyHz = 100.0;
// Command receive timeout passed to the fake server (4 cycles at default rate).
constexpr absl::Duration kReceiveTimeout = absl::Milliseconds(40);
// Client UDP read timeout when waiting for an expected periodic status packet.
constexpr absl::Duration kClientReadTimeout = absl::Milliseconds(200);
// Shorter client read timeout used to assert that no telemetry packet arrives.
constexpr absl::Duration kSilenceCheckTimeout = absl::Milliseconds(80);
// Joint-angle comparison tolerance accounting for float32 wire serialization.
constexpr double kAngleToleranceRad = 1e-4;

struct ExpectedStatusFlags {
  bool ready = true;
  bool waiting = false;
  bool received = false;
  bool moving = false;
};

MATCHER_P(HasStatusFlags, expected, "") {
  const bool matches = arg.IsSystemReady() == expected.ready &&
                       arg.IsWaitingForCommandPacket() == expected.waiting &&
                       arg.IsCommandPacketReceived() == expected.received &&
                       arg.IsRobotMoving() == expected.moving;
  if (!matches) {
    *result_listener << "status flags {ready=" << arg.IsSystemReady()
                     << ", waiting=" << arg.IsWaitingForCommandPacket()
                     << ", received=" << arg.IsCommandPacketReceived()
                     << ", moving=" << arg.IsRobotMoving()
                     << "} != expected {ready=" << expected.ready
                     << ", waiting=" << expected.waiting
                     << ", received=" << expected.received
                     << ", moving=" << expected.moving << "}";
  }
  return matches;
}

class FakeStreamMotionServerTest
    : public TestWithParam<FanucConfig::StreamMotionProtocol> {
 protected:
  void SetUp() override {
    StartServerAndClient(kControlFrequencyHz, kReceiveTimeout,
                         kClientReadTimeout);
  }

  void TearDown() override {
    if (server_) {
      ASSERT_OK(server_->Stop());
    }
  }

  void StartServerAndClient(const double control_frequency_hz,
                            const absl::Duration receive_timeout,
                            const absl::Duration client_read_timeout) {
    if (server_) {
      ASSERT_OK(server_->Stop());
      server_.reset();
    }
    const int port = tsl::net::PickUnusedPortOrDie();
    ASSERT_GE(port, 0);
    ASSERT_LE(port, 65535);
    port_ = static_cast<uint16_t>(port);

    ASSERT_OK_AND_ASSIGN(server_,
                         FakeStreamMotionServerFactory::Create(
                             {.host_ip = std::string(kHostIp),
                              .port = port_,
                              .control_frequency_hz = control_frequency_hz,
                              .receive_timeout = receive_timeout},
                             GetParam()));
    ASSERT_OK(server_->Start());

    ASSERT_OK_AND_ASSIGN(
        client_,
        stream_motion::StreamMotionClientFactory::Create(
            std::string(kHostIp), port_, client_read_timeout, GetParam()));
  }

  // Reads up to `kMaxStatusPackets` status packets and returns the first one
  // satisfying `predicate`, ignoring any earlier packets already in flight.
  std::optional<stream_motion::GeneralizedStatus> ReadStatusUntil(
      absl::FunctionRef<bool(const stream_motion::GeneralizedStatus&)>
          predicate) {
    constexpr int kMaxStatusPackets = 10;
    for (int i = 0; i < kMaxStatusPackets; ++i) {
      std::optional<absl::Time> receive_time;
      const RealtimeStatusOr<stream_motion::GeneralizedStatus> packet =
          client_->ReadStatus(/*read_ios=*/false,
                              /*check_for_stale_data=*/false, receive_time);
      if (!packet.ok()) {
        ADD_FAILURE() << "ReadStatus failed while waiting for expected packet: "
                      << packet.status();
        return std::nullopt;
      }
      if (predicate(*packet)) {
        return *packet;
      }
    }
    return std::nullopt;
  }

  uint16_t port_;
  std::unique_ptr<FakeStreamMotionServer> server_;
  std::unique_ptr<stream_motion::StreamMotionClientInterface> client_;
};

TEST_P(FakeStreamMotionServerTest, DoesNotPublishTelemetryBeforeStart) {
  server_->StartStreamMotion();
  // Exchange a non-start packet so the server records the client address.
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(const stream_motion::Limits limits,
                                    client_->ReadLimits(/*num_joints=*/6));
  EXPECT_GT(limits.max_tcp_speed, 0.0);

  client_->SetTimeout(kSilenceCheckTimeout);
  std::optional<absl::Time> receive_time;
  EXPECT_THAT(client_->ReadStatus(/*read_ios=*/false,
                                  /*check_for_stale_data=*/false, receive_time),
              RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
}

TEST_P(FakeStreamMotionServerTest,
       PublishesPeriodicTelemetryWithoutCommandPackets) {
  server_->StartStreamMotion();
  INTRINSIC_RT_ASSERT_OK(client_->StartCommunication());

  for (int i = 0; i < 5; ++i) {
    std::optional<absl::Time> receive_time;
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
        const stream_motion::GeneralizedStatus status,
        client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                            receive_time));
    EXPECT_THAT(status.status,
                HasStatusFlags(ExpectedStatusFlags{.ready = true,
                                                   .waiting = true,
                                                   .received = false,
                                                   .moving = false}));
  }

  // Deactivating the Stream Motion program clears bit 0 while periodic
  // telemetry continues.
  server_->StopStreamMotion();
  const std::optional<stream_motion::GeneralizedStatus> inactive_status =
      ReadStatusUntil([](const stream_motion::GeneralizedStatus& s) {
        return !s.status.IsWaitingForCommandPacket();
      });
  ASSERT_TRUE(inactive_status.has_value());
  EXPECT_THAT(inactive_status->status,
              HasStatusFlags(ExpectedStatusFlags{.ready = true,
                                                 .waiting = false,
                                                 .received = false,
                                                 .moving = false}));
}

TEST_P(FakeStreamMotionServerTest,
       CommandUpdatesStatusAndTelemetryContinuesWithoutCommands) {
  server_->StartStreamMotion();
  INTRINSIC_RT_ASSERT_OK(client_->StartCommunication());

  // Drain the initial status packet sent on `StartCommunication`.
  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_ASSERT_OK(client_->ReadStatus(
      /*read_ios=*/false, /*check_for_stale_data=*/false, receive_time));

  constexpr double kTargetJoint0Rad = 0.25;
  stream_motion::GeneralizedCommand command{
      .is_last_command = false,
      .do_motion_control = true,
  };
  command.command[0] = kTargetJoint0Rad;
  INTRINSIC_RT_ASSERT_OK(client_->WriteCommand(command));

  const std::optional<stream_motion::GeneralizedStatus> command_reply =
      ReadStatusUntil([](const stream_motion::GeneralizedStatus& s) {
        return s.status.IsCommandPacketReceived();
      });
  ASSERT_TRUE(command_reply.has_value());
  EXPECT_THAT(
      command_reply->status,
      HasStatusFlags(ExpectedStatusFlags{
          .ready = true, .waiting = true, .received = true, .moving = true}));
  EXPECT_NEAR(command_reply->joint_angles[0], kTargetJoint0Rad,
              kAngleToleranceRad);

  // Stop sending commands without setting `is_last_command` and verify
  // periodic telemetry continues through and past `receive_timeout`.
  for (int i = 0; i < 8; ++i) {
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
        const stream_motion::GeneralizedStatus idle_status,
        client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                            receive_time));
    EXPECT_THAT(idle_status.status,
                HasStatusFlags(ExpectedStatusFlags{.ready = true,
                                                   .waiting = true,
                                                   .received = false,
                                                   .moving = false}));
    EXPECT_NEAR(idle_status.joint_angles[0], kTargetJoint0Rad,
                kAngleToleranceRad);
  }
}

TEST_P(FakeStreamMotionServerTest,
       LastCommandClearsWaitingFlagWhileTelemetryContinues) {
  server_->StartStreamMotion();
  INTRINSIC_RT_ASSERT_OK(client_->StartCommunication());

  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_ASSERT_OK(client_->ReadStatus(
      /*read_ios=*/false, /*check_for_stale_data=*/false, receive_time));

  stream_motion::GeneralizedCommand last_command{
      .is_last_command = true,
      .do_motion_control = true,
  };
  INTRINSIC_RT_ASSERT_OK(client_->WriteCommand(last_command));

  const std::optional<stream_motion::GeneralizedStatus> last_reply =
      ReadStatusUntil([](const stream_motion::GeneralizedStatus& s) {
        return s.status.IsCommandPacketReceived();
      });
  ASSERT_TRUE(last_reply.has_value());
  EXPECT_THAT(
      last_reply->status,
      HasStatusFlags(ExpectedStatusFlags{
          .ready = true, .waiting = false, .received = true, .moving = false}));

  // Periodic telemetry continues after the last command with waiting=false.
  for (int i = 0; i < 3; ++i) {
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
        const stream_motion::GeneralizedStatus post_last_status,
        client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                            receive_time));
    EXPECT_THAT(post_last_status.status,
                HasStatusFlags(ExpectedStatusFlags{.ready = true,
                                                   .waiting = false,
                                                   .received = false,
                                                   .moving = false}));
  }
}

TEST_P(FakeStreamMotionServerTest, StopsPublishingTelemetryAfterStop) {
  server_->StartStreamMotion();
  INTRINSIC_RT_ASSERT_OK(client_->StartCommunication());

  std::optional<absl::Time> receive_time;
  INTRINSIC_RT_ASSERT_OK(client_->ReadStatus(
      /*read_ios=*/false, /*check_for_stale_data=*/false, receive_time));

  INTRINSIC_RT_ASSERT_OK(client_->StopCommunication());

  // Drain any in-flight packet plus the final stop response, then confirm no
  // further telemetry packets arrive.
  client_->SetTimeout(kSilenceCheckTimeout);
  bool timed_out = false;
  for (int i = 0; i < 5; ++i) {
    const RealtimeStatusOr<stream_motion::GeneralizedStatus> packet =
        client_->ReadStatus(/*read_ios=*/false, /*check_for_stale_data=*/false,
                            receive_time);
    if (!packet.ok()) {
      EXPECT_THAT(packet.status(),
                  RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
      timed_out = true;
      break;
    }
  }
  EXPECT_TRUE(timed_out);
}

TEST_P(FakeStreamMotionServerTest, ValidatesConfigBounds) {
  for (const double invalid_frequency :
       {0.0, 0.5, -50.0, 1001.0, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity()}) {
    const int unused_port = tsl::net::PickUnusedPortOrDie();
    EXPECT_THAT(FakeStreamMotionServerFactory::Create(
                    {.host_ip = std::string(kHostIp),
                     .port = static_cast<uint16_t>(unused_port),
                     .control_frequency_hz = invalid_frequency},
                    GetParam()),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  for (const size_t invalid_dof :
       {size_t{0}, stream_motion::kMaxAxisNumber + 1}) {
    const int unused_port = tsl::net::PickUnusedPortOrDie();
    EXPECT_THAT(FakeStreamMotionServerFactory::Create(
                    {.host_ip = std::string(kHostIp),
                     .port = static_cast<uint16_t>(unused_port),
                     .num_dof = invalid_dof},
                    GetParam()),
                StatusIs(absl::StatusCode::kInvalidArgument));
  }

  for (const double valid_frequency : {1.0, 1000.0}) {
    const int boundary_port = tsl::net::PickUnusedPortOrDie();
    EXPECT_OK(FakeStreamMotionServerFactory::Create(
        {.host_ip = std::string(kHostIp),
         .port = static_cast<uint16_t>(boundary_port),
         .num_dof = stream_motion::kMaxAxisNumber,
         .control_frequency_hz = valid_frequency},
        GetParam()));
  }
}

INSTANTIATE_TEST_SUITE_P(
    StreamMotionProtocols, FakeStreamMotionServerTest,
    Values(FanucConfig::STRICT_STREAM_MOTION_PROTOCOL,
           FanucConfig::AUTO_CLAMPING_STREAM_MOTION_PROTOCOL),
    [](const TestParamInfo<FanucConfig::StreamMotionProtocol>& info) {
      return FanucConfig::StreamMotionProtocol_Name(info.param);
    });

}  // namespace
}  // namespace fanuc
