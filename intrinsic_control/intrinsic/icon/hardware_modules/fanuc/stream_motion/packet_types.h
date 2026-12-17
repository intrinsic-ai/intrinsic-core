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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_TYPES_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_TYPES_H_

#include <cstdint>

namespace fanuc::stream_motion {

// LINT.IfChange(fanuc_stream_motion_packet_types)

// Stream Motion version: The main difference between the different versions is
// outlined in Appendix E of B-84904EN.
enum class ProtocolVersion : uint32_t {
  kVersion1 = 1,
  // Introduces double precision support for command packets.
  kVersion2 = 2,
  // Communication rate may be throttled when the controller is not able to
  // follow an aggressive trajectory.
  kVersion3 = 3,
  // Auto-clamping Stream Motion protocol: New command packets, relaxed limits,
  // force-torque sensor readings, and support for analog IOs.
  kVersion4 = 4
};

// Stream Motion packet types exchanged between IPC <-> robot.
enum class PacketType : uint32_t {
  // These packet types are part of the initial Stream Motion implementation.
  // Details can be found in the "Stream Motion Operators' Manual" (B-84904EN).
  kStrictStatus = 0,
  kStrictCommandSinglePrecision = 1,
  kStatusOutputStop = 2,
  kLimitsGet = 3,
  kCurrentCommandPosition = 4,
  // Double precision command packets were added in version 2 of Stream Motion.
  kStrictCommandDoublePrecision = 5,
  kVersionNumberGet = 6,
  // These packets were added with the ROS 2 driver. All of them require
  // protocol version 3 or later to work.
  kControllerConfigurationGet = 7,
  kControllerConfigurationSet = 8,
  kAutoClampedStatusOutputStart = 200,
  kAutoClampedCommand = 201,
  kAutoClampedStatus = 202,
  kGpioConfigurationSet = 203,
  kAutoClampedStatusWithForce = 204,
  kForceSensorConfigurationSet = 205,
};

// LINT.ThenChange(
//  //intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion/fanuc_stream_motion_dissector.lua
// )

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_TYPES_H_
