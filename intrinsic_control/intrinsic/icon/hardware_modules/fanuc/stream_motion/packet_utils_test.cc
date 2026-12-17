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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"

#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <numbers>

#include "absl/status/status.h"
#include "gtest/gtest.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/math/units.h"

namespace fanuc::stream_motion {
namespace {

using ::intrinsic::icon::RealtimeStatusIs;

struct TestPacket {
  int32_t a_variable;
  double another_variable;
};

using FloatingPointTypes = ::testing::Types<float, double>;

template <typename T>
  requires std::floating_point<T>
class FanucJointAnglesTest : public ::testing::Test {};

TYPED_TEST_SUITE(FanucJointAnglesTest, FloatingPointTypes);

TYPED_TEST(FanucJointAnglesTest, ConvertJoint2And3ToFanuc) {
  using T = TypeParam;
  EXPECT_NEAR(ConvertCoupledJoint2And3ToFanuc(T{10}, T{20}), T{10}, 1e-5);
  EXPECT_NEAR(ConvertCoupledJoint2And3ToFanuc(T{-10}, T{20}), T{30}, 1e-5);
}

TYPED_TEST(FanucJointAnglesTest, ConvertJoint2And3FromFanuc) {
  using T = TypeParam;
  EXPECT_NEAR(ConvertCoupledJoint2And3FromFanuc(T{10}, T{10}), T{20}, 1e-5);
  EXPECT_NEAR(ConvertCoupledJoint2And3FromFanuc(T{-10}, T{30}), T{20}, 1e-5);
}

TYPED_TEST(FanucJointAnglesTest, CopyJointAnglesFromFanuc) {
  using T = TypeParam;
  constexpr size_t num_joints{6};
  constexpr std::array<intrinsic::icon::BigEndian<T>, num_joints> fanuc_angles =
      {60.0, 50.0, 40.0, 30.0, 20.0, 10.0};
  constexpr std::array<T, num_joints> expected_icon_angles = {
      intrinsic::DegToRad(T{60.0}), intrinsic::DegToRad(T{50.0}),
      intrinsic::DegToRad(T{90.0}), intrinsic::DegToRad(T{30.0}),
      intrinsic::DegToRad(T{20.0}), intrinsic::DegToRad(T{10.0})};

  std::array<T, num_joints> icon_angles;
  INTRINSIC_RT_EXPECT_OK(CopyJointAnglesFromFanuc(
      absl::MakeConstSpan(fanuc_angles), absl::MakeSpan(icon_angles)));

  EXPECT_THAT(icon_angles, ::testing::Pointwise(::testing::FloatNear(1e-5),
                                                expected_icon_angles));
}

TYPED_TEST(FanucJointAnglesTest, CopyJointAnglesToFanuc) {
  using T = TypeParam;
  constexpr size_t num_joints{6};
  constexpr std::array<T, num_joints> icon_angles = {
      intrinsic::DegToRad(T{10.0}), intrinsic::DegToRad(T{20.0}),
      intrinsic::DegToRad(T{30.0}), intrinsic::DegToRad(T{40.0}),
      intrinsic::DegToRad(T{50.0}), intrinsic::DegToRad(T{60.0})};
  constexpr std::array<T, num_joints> expected_fanuc_angles = {
      10.0, 20.0, 10.0, 40.0, 50.0, 60.0};

  std::array<intrinsic::icon::BigEndian<T>, num_joints> fanuc_angles;
  INTRINSIC_RT_EXPECT_OK(CopyJointAnglesToFanuc(
      absl::MakeConstSpan(icon_angles), absl::MakeSpan(fanuc_angles)));

  for (size_t i = 0; i < num_joints; ++i) {
    EXPECT_NEAR(fanuc_angles[i].Load(), expected_fanuc_angles[i], 1e-3);
  }
}

TEST(ParsePacketTypeTest, ParsePacketTypeSuccess) {
  constexpr auto header_size{sizeof(PacketHeader)};
  constexpr PacketHeader header{.pkt_type = PacketType::kStrictStatus};
  std::array<uint8_t, header_size> data;
  std::memcpy(data.data(), &header, header_size);

  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(const auto packet_type,
                                    ParsePacketType(data, data.size()));
  EXPECT_EQ(packet_type, PacketType::kStrictStatus);
}

TEST(ParsePacketTypeTest, ParsePacketTypeFailsOnTooSmall) {
  constexpr auto header_size{sizeof(PacketHeader)};
  std::array<uint8_t, header_size - 1> data;
  EXPECT_THAT(ParsePacketType(data, data.size()),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ParsePacketTypeTest,
     ParsePacketTypeFailsWhenReceivedSizeShorterThanHeader) {
  constexpr auto header_size{sizeof(PacketHeader)};
  constexpr PacketHeader header{.pkt_type = PacketType::kAutoClampedStatus};
  std::array<uint8_t, kMaxPacketSize> data{};
  std::memcpy(data.data(), &header, header_size);

  constexpr std::array<int64_t, 4> invalid_received_sizes = {
      -1, 0, 1, static_cast<int64_t>(header_size) - 1};
  for (const int64_t received_size : invalid_received_sizes) {
    EXPECT_THAT(ParsePacketType(data, received_size),
                RealtimeStatusIs(absl::StatusCode::kInvalidArgument))
        << "received_size: " << received_size;
  }
}

TEST(ParsePacketTypeTest, ParsePacketTypeFailsWhenBufferShorterThanHeader) {
  constexpr auto header_size{sizeof(PacketHeader)};
  std::array<uint8_t, header_size - 1> data{};

  EXPECT_THAT(ParsePacketType(data, static_cast<int64_t>(header_size)),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(ParsePacketTypeTest, ParsePacketTypeSucceedsOnLargerBuffer) {
  constexpr auto header_size{sizeof(PacketHeader)};
  constexpr PacketHeader header{.pkt_type = PacketType::kAutoClampedStatus};
  std::array<uint8_t, kMaxPacketSize> data{};
  std::memcpy(data.data(), &header, header_size);

  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(const auto packet_type,
                                    ParsePacketType(data, header_size));
  EXPECT_EQ(packet_type, PacketType::kAutoClampedStatus);
}

class ParsePacketTest : public ::testing::Test {
 protected:
  void SetUp() override {
    expected_packet_.a_variable = 7;
    expected_packet_.another_variable = 9.3;
    std::memcpy(data_.data(), &expected_packet_, packet_size_);
  }

  static constexpr auto packet_size_{sizeof(TestPacket)};
  TestPacket expected_packet_;
  std::array<uint8_t, packet_size_> data_;
};

TEST_F(ParsePacketTest, ParsePacketSuccess) {
  ASSERT_OK_AND_ASSIGN(const auto parsed_packet,
                       ParsePacket<TestPacket>(data_, packet_size_));
  EXPECT_EQ(parsed_packet.a_variable, expected_packet_.a_variable);
  EXPECT_FLOAT_EQ(parsed_packet.another_variable,
                  expected_packet_.another_variable);
}

TEST_F(ParsePacketTest, ParsePacketFailsOnWrongSize) {
  EXPECT_THAT(ParsePacket<TestPacket>(data_, packet_size_ - 1),
              RealtimeStatusIs(absl::StatusCode::kInternal));
  EXPECT_THAT(ParsePacket<TestPacket>(data_, -1),
              RealtimeStatusIs(absl::StatusCode::kInternal));
}

TEST_F(ParsePacketTest, ParsePacketFailsOnWrongType) {
  EXPECT_THAT(ParsePacket<int>(data_, packet_size_),
              RealtimeStatusIs(absl::StatusCode::kInternal));
}

TEST_F(ParsePacketTest, ParsePacketFailsOnBufferSmallerThanPacket) {
  std::array<uint8_t, packet_size_ - 1> short_buffer{};
  EXPECT_THAT(ParsePacket<TestPacket>(short_buffer, packet_size_),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(StatusTest, DefaultsToZero) {
  const Status status;
  EXPECT_EQ(status.ToByte(), 0);
  EXPECT_FALSE(status.IsWaitingForCommandPacket());
  EXPECT_FALSE(status.IsCommandPacketReceived());
  EXPECT_FALSE(status.IsSystemReady());
  EXPECT_FALSE(status.IsRobotMoving());
  EXPECT_EQ(status.Frequency(), 0);
}

TEST(StatusTest, SettersAndToByteRoundTrip) {
  Status status;
  status.SetWaitingForCommandPacket(true);
  EXPECT_EQ(status.ToByte(), 0b00000001);
  EXPECT_TRUE(status.IsWaitingForCommandPacket());

  status.SetCommandPacketReceived(true);
  EXPECT_EQ(status.ToByte(), 0b00000011);
  EXPECT_TRUE(status.IsCommandPacketReceived());

  status.SetSystemReady(true);
  EXPECT_EQ(status.ToByte(), 0b00000111);
  EXPECT_TRUE(status.IsSystemReady());

  status.SetRobotMoving(true);
  EXPECT_EQ(status.ToByte(), 0b00001111);
  EXPECT_TRUE(status.IsRobotMoving());

  INTRINSIC_RT_EXPECT_OK(status.SetFrequency(5));
  EXPECT_EQ(status.Frequency(), 5);
  EXPECT_EQ(status.ToByte(), 0b01011111);

  // Clearing individual bits preserves other bits and frequency.
  status.SetWaitingForCommandPacket(false);
  status.SetRobotMoving(false);
  EXPECT_EQ(status.ToByte(), 0b01010110);

  // Round-trip through raw byte.
  const Status parsed(status.ToByte());
  EXPECT_FALSE(parsed.IsWaitingForCommandPacket());
  EXPECT_TRUE(parsed.IsCommandPacketReceived());
  EXPECT_TRUE(parsed.IsSystemReady());
  EXPECT_FALSE(parsed.IsRobotMoving());
  EXPECT_EQ(parsed.Frequency(), 5);
}

TEST(StatusTest, SetFrequencyRejectsOutOfRangeValue) {
  Status status;
  status.SetSystemReady(true);
  INTRINSIC_RT_EXPECT_OK(status.SetFrequency(3));
  const uint8_t before = status.ToByte();

  EXPECT_THAT(status.SetFrequency(16),
              RealtimeStatusIs(absl::StatusCode::kInvalidArgument,
                               ::testing::AllOf(::testing::HasSubstr("16"),
                                                ::testing::HasSubstr("15"))));
  EXPECT_EQ(status.ToByte(), before);
}

TEST(RobotStatusTest, DefaultsToZero) {
  const RobotStatus robot_status;
  EXPECT_EQ(robot_status.ToByte(), 0);
  EXPECT_FALSE(robot_status.IsError());
  EXPECT_FALSE(robot_status.IsTeachPendantEnabled());
  EXPECT_FALSE(robot_status.IsEmergencyStopped());
}

TEST(RobotStatusTest, SettersAndToByteRoundTrip) {
  RobotStatus robot_status;
  robot_status.SetError(true);
  EXPECT_EQ(robot_status.ToByte(), 0b00000001);
  EXPECT_TRUE(robot_status.IsError());

  robot_status.SetTeachPendantEnabled(true);
  EXPECT_EQ(robot_status.ToByte(), 0b00000011);
  EXPECT_TRUE(robot_status.IsTeachPendantEnabled());

  robot_status.SetEmergencyStopped(true);
  EXPECT_EQ(robot_status.ToByte(), 0b00000111);
  EXPECT_TRUE(robot_status.IsEmergencyStopped());

  robot_status.SetTeachPendantEnabled(false);
  EXPECT_EQ(robot_status.ToByte(), 0b00000101);

  const RobotStatus parsed(robot_status.ToByte());
  EXPECT_TRUE(parsed.IsError());
  EXPECT_FALSE(parsed.IsTeachPendantEnabled());
  EXPECT_TRUE(parsed.IsEmergencyStopped());
}

}  // namespace
}  // namespace fanuc::stream_motion
