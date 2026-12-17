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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"

#include <concepts>
#include <type_traits>

#include "gtest/gtest.h"

namespace fanuc::stream_motion {
namespace {

// Helpers for testing whether packets fulfil packet structure.
template <typename T>
concept Packet = std::is_standard_layout_v<T> && requires(T t) {
  // Any packet has to have pkt_type as its first class member.
  { t.pkt_type } -> std::same_as<intrinsic::icon::BigEndian<PacketType>&>;
  requires offsetof(T, pkt_type) == 0;
};

template <typename T>
concept PacketWithVersion = Packet<T> && requires(T t) {
  // Any versioned packet additionally has to have version as its second class
  // member.
  { t.version } -> std::same_as<intrinsic::icon::BigEndian<ProtocolVersion>&>;
  requires offsetof(T, version) == sizeof(PacketType);
};

TEST(StreamMotionPacketsTest, PacketSizes) {
  // Expected sizes for the packets are given in the Stream Motion manuals as
  // well as compared to the https://github.com/FANUC-CORPORATION/fanuc_driver.
  EXPECT_EQ(sizeof(PacketHeader), 4);
  EXPECT_EQ(sizeof(StrictStatusOutputStartPacket), 2 * 4);
  EXPECT_EQ(sizeof(StrictStatusPacket), 3 * 4 + 2 * 1 + 3 * 2 + 28 * 4);
  EXPECT_EQ(sizeof(StrictCommandSinglePrecisionPacket),
            3 * 4 + 2 * 1 + 2 * 2 + 2 * 1 + 4 * 2 + 9 * 4);
  EXPECT_EQ(sizeof(StatusOutputStopPacket), 2 * 4);
  EXPECT_EQ(sizeof(LimitsGetRequestPacket), 4 * 4);
  EXPECT_EQ(sizeof(LimitsGetResponsePacket), 46 * 4);
  EXPECT_EQ(sizeof(CurrentCommandPositionRequestPacket), 2 * 4);
  EXPECT_EQ(sizeof(CurrentCommandPositionResponsePacket), 21 * 4);
  EXPECT_EQ(sizeof(StrictCommandDoublePrecisionPacket),
            3 * 4 + 2 * 1 + 2 * 2 + 2 * 1 + 4 * 2 + 4 + 9 * 8);
  EXPECT_EQ(sizeof(VersionNumberGetPacket), 2 * 4);
  EXPECT_EQ(sizeof(ControllerConfigurationGetPacket), 7 * 4);
  EXPECT_EQ(sizeof(ControllerConfigurationSetPacket), 7 * 4);
  EXPECT_EQ(sizeof(AutoClampedStatusOutputStartPacket), 2 * 4);
  EXPECT_EQ(sizeof(AutoClampedCommandPacket),
            3 * 4 + 2 * 1 + 1 * 2 + 9 * 8 + 256 * 1);
  EXPECT_EQ(sizeof(AutoClampedStatusPacket), 3 * 4 + 4 * 1 + 29 * 4 + 256 * 1);
  EXPECT_EQ(sizeof(GpioConfiguration), 4 * 4);
  EXPECT_EQ(sizeof(GpioConfigurationSetRequestPacket), 2 * 4 + 32 * 4 * 4);
  EXPECT_EQ(sizeof(GpioConfigurationSetResponsePacket), 3 * 4);
  EXPECT_EQ(sizeof(AutoClampedStatusWithForcePacket),
            3 * 4 + 4 * 1 + 36 * 4 + 256 * 1);
  EXPECT_EQ(sizeof(ForceSensorConfigurationSetPacket), 4 * 4);
}

TEST(StreamMotionPacketsTest, PacketsMatchStructure) {
  EXPECT_TRUE(Packet<PacketHeader>);
  EXPECT_TRUE(PacketWithVersion<StrictStatusOutputStartPacket>);
  EXPECT_TRUE(PacketWithVersion<StrictStatusPacket>);
  EXPECT_TRUE(PacketWithVersion<StrictCommandSinglePrecisionPacket>);
  EXPECT_TRUE(PacketWithVersion<StatusOutputStopPacket>);
  EXPECT_TRUE(PacketWithVersion<LimitsGetRequestPacket>);
  EXPECT_TRUE(PacketWithVersion<LimitsGetResponsePacket>);
  EXPECT_TRUE(PacketWithVersion<CurrentCommandPositionRequestPacket>);
  EXPECT_TRUE(PacketWithVersion<CurrentCommandPositionResponsePacket>);
  EXPECT_TRUE(PacketWithVersion<StrictCommandDoublePrecisionPacket>);
  EXPECT_TRUE(PacketWithVersion<ControllerConfigurationGetPacket>);
  EXPECT_TRUE(PacketWithVersion<ControllerConfigurationSetPacket>);
  EXPECT_TRUE(PacketWithVersion<AutoClampedStatusOutputStartPacket>);
  EXPECT_TRUE(PacketWithVersion<AutoClampedCommandPacket>);
  EXPECT_TRUE(PacketWithVersion<AutoClampedStatusPacket>);
  EXPECT_TRUE(PacketWithVersion<GpioConfigurationSetRequestPacket>);
  EXPECT_TRUE(Packet<GpioConfigurationSetResponsePacket>);
  EXPECT_TRUE(PacketWithVersion<AutoClampedStatusWithForcePacket>);
  EXPECT_TRUE(PacketWithVersion<ForceSensorConfigurationSetPacket>);
}

}  // namespace
}  // namespace fanuc::stream_motion
