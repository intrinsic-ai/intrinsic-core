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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_UTILS_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_UTILS_H_

#include <bitset>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <type_traits>

#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/byte_order.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/math/units.h"

namespace fanuc::stream_motion {

// Helper functions for parsing raw packet structures into classes that allow
// convenient access of the data.

// In FANUC robots joints 2 and 3 are mechanically coupled. For the strict
// Stream Motion packets as well as the joint angles read from OPC UA, the joint
// angles have to be converted to our notation. The following utility functions
// help with converting the two notations.

// Returns the value for joint 3 converted to our convention without mechanical
// coupling.
template <typename T>
  requires std::floating_point<T>
inline constexpr auto ConvertCoupledJoint2And3FromFanuc(
    const T joint2, const T joint3) noexcept {
  return joint2 + joint3;
}

// Returns the value for joint 3 with the mechanical joint coupling.
template <typename T>
  requires std::floating_point<T>
inline constexpr auto ConvertCoupledJoint2And3ToFanuc(const T joint2,
                                                      const T joint3) noexcept {
  return joint3 - joint2;
}

// Parse the joint angles in degrees, convert to radians and convert joint
// angles from FANUC convention.
// For the auto-clamping Stream Motion protocol this conversion does not have to
// be applied.
template <typename T>
  requires std::floating_point<T>
intrinsic::icon::RealtimeStatus ConvertJointsFromFanuc(absl::Span<T> angles) {
  if (angles.size() < 6) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Too few angles to be converted to FANUC notation (", angles.size(),
            " < ", 6, ")."));
  }
  for (auto& angle : angles) {
    angle = intrinsic::DegToRad(angle);
  }
  angles[2] = ConvertCoupledJoint2And3FromFanuc(angles[1], angles[2]);
  return intrinsic::icon::OkStatus();
}

// Parse the joint angles in radians, convert to degrees and account for joint
// 2 and 3 coupling. For the auto-clamping Stream Motion protocol this
// conversion does not have to be applied.
template <typename T>
  requires std::floating_point<T>
intrinsic::icon::RealtimeStatus ConvertJointsToFanuc(
    absl::Span<intrinsic::icon::BigEndian<T>> angles) {
  if (angles.size() < 6) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Too few angles to be converted to FANUC notation (", angles.size(),
            " < ", 6, ")."));
  }
  for (auto& angle : angles) {
    angle = intrinsic::RadToDeg(static_cast<T>(angle));
  }
  angles[2] = ConvertCoupledJoint2And3ToFanuc(static_cast<T>(angles[1]),
                                              static_cast<T>(angles[2]));
  return intrinsic::icon::OkStatus();
}

// Copy the joint angles, automatically convert the convention from FANUC to
// ICON and convert the endianness.
// Currently we assume that all joints inside the buffer are joint angles. This
// does not work for linear axes.
template <typename T>
  requires std::floating_point<T>
[[nodiscard]]
intrinsic::icon::RealtimeStatus CopyJointAnglesFromFanuc(
    absl::Span<const intrinsic::icon::BigEndian<T>> fanuc_angles,
    absl::Span<T> icon_angles) {
  if (!intrinsic::icon::CopyTo(fanuc_angles, icon_angles)) {
    return intrinsic::icon::InternalError("Failed to copy joint angles!");
  }
  return ConvertJointsFromFanuc(icon_angles);
}

// Copy the joint angles, automatically convert the convention from ICON to
// FANUC and convert the endianness.
// Currently we assume that all joints inside the buffer are joint angles. This
// does not work for linear axes.
template <typename T>
  requires std::floating_point<T>
[[nodiscard]]
intrinsic::icon::RealtimeStatus CopyJointAnglesToFanuc(
    absl::Span<const T> icon_angles,
    absl::Span<intrinsic::icon::BigEndian<T>> fanuc_angles) {
  if (!intrinsic::icon::CopyTo(icon_angles, fanuc_angles)) {
    return intrinsic::icon::InternalError("Failed to copy joint angles!");
  }
  return ConvertJointsToFanuc(fanuc_angles);
}

// Parses only the header so that the packet can be dispatched to the right
// packet handler function.
intrinsic::icon::RealtimeStatusOr<PacketHeader> ParseHeader(
    absl::Span<const uint8_t> packet_data, const int64_t received_size);

// Parses the packet type from the header so that the packet can be dispatched
// to the right packet handler function.
intrinsic::icon::RealtimeStatusOr<PacketType> ParsePacketType(
    absl::Span<const uint8_t> packet_data, const int64_t received_size);

// Parses received data to the corresponding packet.
template <typename T>
intrinsic::icon::RealtimeStatusOr<T> ParsePacket(
    absl::Span<const uint8_t> packet_data, const int64_t received_size) {
  constexpr auto expected_packet_size{sizeof(T)};
  if (received_size < 0 ||
      static_cast<size_t>(received_size) != expected_packet_size) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Packet size mismatch (expected: ", expected_packet_size,
            " received: ", received_size, ")."));
  }
  if (packet_data.size() < expected_packet_size) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Packet buffer (", packet_data.size(),
            ") shorter than expected packet (", expected_packet_size, ")."));
  }
  T packet;
  std::memcpy(&packet, packet_data.data(), expected_packet_size);
  return packet;
}

// The following structs are useful for extracting and setting the individual
// bits of a FANUC system status.
class Status {
 public:
  explicit Status(const uint8_t status = 0)
      : flags_{status},
        frequency_{static_cast<uint8_t>(status >> kFrequencyBitOffset)} {}

  // Returns true while program is running on controller and until last data
  // flag is received.
  bool IsWaitingForCommandPacket() const { return flags_.test(0); }
  void SetWaitingForCommandPacket(const bool waiting) {
    flags_.set(0, waiting);
  }

  // Whether a command packet has been received or not.
  bool IsCommandPacketReceived() const { return flags_.test(1); }
  void SetCommandPacketReceived(const bool received) {
    flags_.set(1, received);
  }

  // Whether the system is ready or not.
  bool IsSystemReady() const { return flags_.test(2); }
  void SetSystemReady(const bool ready) { flags_.set(2, ready); }

  // Whether the robot is currently in motion or not.
  bool IsRobotMoving() const { return flags_.test(3); }
  void SetRobotMoving(const bool moving) { flags_.set(3, moving); }

  // Output frequency of the status packets. 1 in case the status is outputted
  // once every communication cycle, n in case deceleration processing occurs
  // and it is only outputted every n iterations.
  // Only introduced in version 3.
  uint8_t Frequency() const { return frequency_; }
  // Sets the upper 4 bits (0-15) encoding the status packet output frequency.
  // Returns an InvalidArgumentError if `frequency` exceeds 4 bits (> 15).
  intrinsic::icon::RealtimeStatus SetFrequency(const uint8_t frequency) {
    if (frequency > kMaxFrequency) {
      return intrinsic::icon::InvalidArgumentError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Status frequency (", static_cast<uint32_t>(frequency),
              ") exceeds maximum (", static_cast<uint32_t>(kMaxFrequency),
              ")."));
    }
    frequency_ = frequency;
    return intrinsic::icon::OkStatus();
  }

  // Returns the raw 8-bit representation of the status field.
  uint8_t ToByte() const {
    const uint8_t flags = static_cast<uint8_t>(flags_.to_ulong());
    return static_cast<uint8_t>(flags | (frequency_ << kFrequencyBitOffset));
  }

 private:
  static constexpr size_t kNumFlagBits = 4;
  static constexpr size_t kFrequencyBitOffset = kNumFlagBits;
  static constexpr size_t kFrequencyBitWidth = 4;
  static constexpr uint8_t kMaxFrequency = (1U << kFrequencyBitWidth) - 1;

  std::bitset<kNumFlagBits> flags_;
  uint8_t frequency_ = 0;
};

// Status of the robot introduced with the auto-clamping Stream Motion protocol.
class RobotStatus {
 public:
  explicit RobotStatus(const uint8_t status = 0) : status_{status} {}

  // Whether the robot is currently in error or not.
  bool IsError() const { return status_.test(0); }
  void SetError(const bool error) { status_.set(0, error); }

  // Whether the teach pendant is currently enabled or not.
  bool IsTeachPendantEnabled() const { return status_.test(1); }
  void SetTeachPendantEnabled(const bool enabled) { status_.set(1, enabled); }

  // Whether the e-stop is currently pressed or not.
  bool IsEmergencyStopped() const { return status_.test(2); }
  void SetEmergencyStopped(const bool estopped) { status_.set(2, estopped); }

  // Returns the raw 8-bit representation of the robot status field.
  uint8_t ToByte() const { return static_cast<uint8_t>(status_.to_ulong()); }

 private:
  std::bitset<8> status_;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKET_UTILS_H_
