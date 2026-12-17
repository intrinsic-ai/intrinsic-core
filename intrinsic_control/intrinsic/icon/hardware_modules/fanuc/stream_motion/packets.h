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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKETS_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKETS_H_

#include <array>
#include <cstdint>

#include "absl/base/attributes.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/utils/byte_order.h"

// This file contains all of the raw packet data structures that are exchanged
// with the FANUC robot over UDP. For more information refer to the official
// Stream Motion documentation (B-84904EN) and the official FANUC ROS 2 driver
// https://github.com/FANUC-CORPORATION/fanuc_driver.
// Data exchanged with the FANUC robots has to be sent in big endian. The
// following data structures handle the conversion implicitly.

namespace fanuc::stream_motion {

// LINT.IfChange(fanuc_stream_motion_packets)

// Maximum number of axes supported in Stream Motion. The first six axes
// correspond to the degrees of freedom of the robot, the last three can be
// used to control external axes.
inline constexpr size_t kMaxAxisNumber{9};

// This is the maximum possible buffer length for I/Os in the auto-clamping
// Stream Motion, currently 256 bytes.
inline constexpr size_t kMaxIoBufferLength{256};
inline constexpr size_t kMaxGpioConfigs{32};
// Every GPIO is padded to 4 bytes.
inline constexpr size_t kGpioPadding{4};
using IoBuffer = std::array<uint8_t, kMaxIoBufferLength>;

// FANUC provides the limits for 20 different TCP speeds. These limits can be
// interpolated to get the limits for a specific TCP speed. For more details see
// appendix B in B-84904EN.
inline constexpr size_t kNumLimitValues{20};

// Largest possible packet size used for communication buffers. This value has
// to be chosen to be bigger than the largest currently supported package.
inline constexpr size_t kMaxPacketSize{1024};

// Whether we do not intend to send further control commands after this packet.
// If we do not set this flag in the last command packet the robot will fault
// assuming we missed a packet.
enum class LastCommand : uint8_t { kFalse = 0, kTrue = 1 };

// Whether the robot should be commanded in Cartesian or joint space.
enum class CommandType : uint8_t { kCartesian = 0, kJoint = 1 };

// Type of the limits to be queried.
enum class LimitType : uint32_t {
  kVelocity = 0,
  kAcceleration = 1,
  kJerk = 2,
};

// Reference for the Cartesian position reported in the status packet.
enum class CartesianPositionReference : uint32_t {
  kFacePlatePosition = 0,
  kTcpPosition = 1
};

// Contact stop status of collaborative robots. For non-collaborative robots
// this will report disabled.
enum class ContactStopStatus : uint8_t {
  kNonCollaborative = 0,
  kSafe = 1,
  kStop = 2,
  kDisabled = 3,
  kEscape = 4
};

// These are the digital output/input types used by strict Stream Motion
// protocol. Analog I/Os are not natively supported but can be read through
// internal remapping to consecutive digital I/Os.
enum class GpioTypeStrictProtocol : uint8_t {
  kNone = 0,
  kDigitalInput = 1,                  // DI
  kDigitalOutput = 2,                 // DO
  kRobotInput = 8,                    // RI
  kRobotOutput = 9,                   // RO
  kStandardOperatorPanelInput = 11,   // SI
  kStandardOperatorPanelOutput = 12,  // SO
  kWeldingInput = 16,                 // WI
  kWeldingOutput = 17,                // WO
  kUserOperatorPanelInput = 20,       // UI
  kUserOperatorPanelOutput = 21,      // UO
  kWeldingStickDetectInput = 26,      // WSI
  kWeldingStickDetectOutput = 27,     // WSO
  kFlag = 35,                         // F
  kMarker = 36                        // M
};

// Supported I/O types that can be read and written via the auto-clamping Stream
// Motion protocol.
enum class GpioTypeAutoClampingProtocol : uint32_t {
  kDigitalOutput = 0,  // DO
  kDigitalInput = 1,   // DI
  kRobotOutput = 2,    // RO
  kRobotInput = 3,     // RI
  kAnalogOutput = 4,   // AO
  kAnalogInput = 5,    // AI
  kFlagRegister = 6,   // F
  kFloatRegister = 7   // Currently not implemented.
};

// Coupled to GpioType above in the auto-clamping Stream Motion protocol.
enum class GpioCommandTypeAutoClampingProtocol : uint32_t {
  kNone = 0,
  // I/O command.
  kIoCmd = 1,
  // I/O state.
  kIoState = 2,
  // Numeric register command.
  kNumRegCmd = 3,
  // Numeric register state.
  kNumRegState = 4
};

// Type of motion control in the auto-clamping Stream Motion protocol.
enum class MotionControl : uint8_t { kIo = 0, kMotionAndIo = 1 };

// Type of the connected force-torque sensor in the auto-clamping Stream Motion
// protocol.
enum class ForceSensorType : uint32_t {
  kUnselected = 0,
  kEmbedded = 1,
  kExternal = 2,
  kUnavailable = 0xFFFFFFFF
};

// Force-torque sensor reset in the auto-clamping Stream Motion protocol.
enum class ForceSensorReset : uint32_t { kDoNothing = 0, kReset = 1 };

// The packet header shared by all Stream Motion messages that can be used to
// dispatch the received packets to the corresponding implementation function.
struct ABSL_ATTRIBUTE_PACKED PacketHeader {
  intrinsic::icon::BigEndian<PacketType> pkt_type;
};

// Packet sent to initiate the output of the status packet.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED StrictStatusOutputStartPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type = PacketType::kStrictStatus;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion2;
};

// Status packet sent periodically after communication has been initiated
// through the status output start packet.
// robot -> IPC
struct ABSL_ATTRIBUTE_PACKED StrictStatusPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type = PacketType::kStrictStatus;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
  // For the first command packet that is sent, set to 1 and then increment by 1
  // at every transmission. 0xFFFFFFFF is followed by 0.
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  // The status of the robot controller. More details on the status can be found
  // in the dedicated class below.
  uint8_t status = 0;
  // Type of the I/O to be read.
  GpioTypeStrictProtocol read_io_type = GpioTypeStrictProtocol::kNone;
  // Index of the I/O to be read. Up to 16 consecutive points from the specified
  // index can be read at the same time.
  intrinsic::icon::BigEndian<uint16_t> read_io_idx = 0;
  // Only I/O corresponding to the set bit of this data is read from the 16
  // consecutive points specified in the read I/O index.
  intrinsic::icon::BigEndian<uint16_t> read_io_mask = 0;
  // The read I/O value for 16 consecutive points. Each bit of data represents
  // ON (1) or OFF (0) for each I/O point.
  intrinsic::icon::BigEndian<uint16_t> read_io_value = 0;
  // The time stamp on the robot that the current position and motor current
  // values correspond to. The units are in ms and the resolution is 2 ms.
  // 0xFFFFFFFF is followed by 0.
  intrinsic::icon::BigEndian<uint32_t> time_stamp = 0;
  // The current robot position (x,y,z) in [mm], followed by the current robot
  // orientation (w,p,r) in [deg] and the extended axis positions of the robot
  // either in [mm] in case of linear axes or in [deg] for rotary axes.
  std::array<intrinsic::icon::BigEndian<float>, 9> cartesian_position{};
  // The current robot position (joint format: j1,j2,j3,j4,j5,j6,j7,j8,j9) in
  // [deg] or [mm] (for linear axes).
  // This is the current servo position (not the current command that is being
  // tracked).
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber> joint_angles{};
  // The robot motor current value. It represents the magnitude of the current
  // that generates torque at each joint. The units are in [A].
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber>
      motor_current_values{};
};

// Command packet that takes a single precision floating point command.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED StrictCommandSinglePrecisionPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kStrictCommandSinglePrecision;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion2;
  // Sequence number has to be incremented for every sent command.
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  // Flag indicating whether the movement shall be stopped after processing this
  // packet. There may be a delay of one packet or more from the transmission of
  // the command packet with 1 set i this data until this is reflected in the
  // status of the status packet due to the robot-side queuing of these packets.
  LastCommand is_last_command = LastCommand::kFalse;
  GpioTypeStrictProtocol read_io_type = GpioTypeStrictProtocol::kNone;
  intrinsic::icon::BigEndian<uint16_t> read_io_idx = 0;
  intrinsic::icon::BigEndian<uint16_t> read_io_mask = 0;
  // Type of the command that we are sending to the robot.
  CommandType data_type = CommandType::kJoint;
  // Similar to the read I/O above just for writing.
  GpioTypeStrictProtocol write_io_type = GpioTypeStrictProtocol::kNone;
  intrinsic::icon::BigEndian<uint16_t> write_io_index = 0;
  intrinsic::icon::BigEndian<uint16_t> write_io_mask = 0;
  // The I/O value to be written to the robot. Represents the state of 16
  // consecutive I/O points. Each bit of this data represents ON (1) or OFF (0).
  intrinsic::icon::BigEndian<uint16_t> write_io_value = 0;
  intrinsic::icon::BigEndian<uint16_t> unused = 0;
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber> command{};
};

// Packet to be sent to stop the output of the status packet.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED StatusOutputStopPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kStatusOutputStop;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion2;
};

// Request to get a single limit from the robot.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED LimitsGetRequestPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type = PacketType::kLimitsGet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
  // The number of the joint: Between 1 and kNumAxes.
  intrinsic::icon::BigEndian<uint32_t> axis_number = 1;
  intrinsic::icon::BigEndian<LimitType> limit_type = LimitType::kVelocity;
};

// Response by the robot containing a single limit.
// robot -> IPC
struct ABSL_ATTRIBUTE_PACKED LimitsGetResponsePacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type = PacketType::kLimitsGet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
  intrinsic::icon::BigEndian<uint32_t> axis_number = 1;
  intrinsic::icon::BigEndian<LimitType> limit_type = LimitType::kVelocity;
  // The maximum velocity configured on the teach pendant in
  // $STMO_GRP[].$MAX_SPD. The unit is [mm/s].
  intrinsic::icon::BigEndian<uint32_t> v_max = 1000;
  // Time interval for making a tentative judgment about exceeding the
  // allowable upper limit. The unit is [s].
  intrinsic::icon::BigEndian<uint32_t> intermediate_check_time = 5;
  // The limit value without payload, the allowable upper limit when moving at a
  // speed of (i+1)/20 or less of vmax.
  // Units are in:
  // - [deg/s] for joint velocity.
  // - [deg/s^2] for joint acceleration.
  // - [deg/s^3] for joint jerk.
  std::array<intrinsic::icon::BigEndian<float>, kNumLimitValues>
      limit_value_no_payload{};
  // The limit value with maximum payload.
  std::array<intrinsic::icon::BigEndian<float>, kNumLimitValues>
      limit_value_max_payload{};
};

// Query the current command position. Contrary to the current servo position
// reported by the status packet this packet contains the command that is
// currently tracked. This packet can only be requested once every 100 ms.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED CurrentCommandPositionRequestPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kCurrentCommandPosition;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
};

// The current command position that is being tracked by the controller.
// robot -> IPC
struct ABSL_ATTRIBUTE_PACKED CurrentCommandPositionResponsePacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kCurrentCommandPosition;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
  intrinsic::icon::BigEndian<uint32_t> time_stamp = 0;
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber>
      cartesian_position{};
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber> joint_angles{};
};

// Command packet with double precision command. It only differs in the used
// data type for the command from the single precision command. Refer to the
// its documentation above for more details.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED StrictCommandDoublePrecisionPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kStrictCommandDoublePrecision;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion2;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  LastCommand is_last_command = LastCommand::kFalse;
  GpioTypeStrictProtocol read_io_type = GpioTypeStrictProtocol::kNone;
  intrinsic::icon::BigEndian<uint16_t> read_io_idx = 0;
  intrinsic::icon::BigEndian<uint16_t> read_io_mask = 0;
  CommandType data_type = CommandType::kJoint;
  GpioTypeStrictProtocol write_io_type = GpioTypeStrictProtocol::kNone;
  intrinsic::icon::BigEndian<uint16_t> write_io_index = 0;
  intrinsic::icon::BigEndian<uint16_t> write_io_mask = 0;
  intrinsic::icon::BigEndian<uint16_t> write_io_value = 0;
  intrinsic::icon::BigEndian<uint16_t> unused_1 = 0;
  intrinsic::icon::BigEndian<uint32_t> unused_2 = 0;
  std::array<intrinsic::icon::BigEndian<double>, kMaxAxisNumber> command{};
};

// Get the highest supported Stream Motion version.
// IPC <-> robot
struct ABSL_ATTRIBUTE_PACKED VersionNumberGetPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kVersionNumberGet;
  // In case of the response: The maximum available version number.
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion1;
};

// Get the current controller configuration.
// IPC <-> robot
struct ABSL_ATTRIBUTE_PACKED ControllerConfigurationGetPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kControllerConfigurationGet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 1;
  // Sampling rate of Stream Motion in [msec].
  intrinsic::icon::BigEndian<uint32_t> sampling_rate = 0;
  // Packet buffer size to start the motion (1-10).
  intrinsic::icon::BigEndian<uint32_t> start_move = 1;
  // Available version of Stream Motion.
  intrinsic::icon::BigEndian<ProtocolVersion> available_version =
      ProtocolVersion::kVersion1;
  intrinsic::icon::BigEndian<CartesianPositionReference> rob_status_use_tcp =
      CartesianPositionReference::kFacePlatePosition;
};

// Set the controller configuration.
// IPC <-> robot
struct ABSL_ATTRIBUTE_PACKED ControllerConfigurationSetPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kControllerConfigurationSet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 1;
  intrinsic::icon::BigEndian<uint32_t> unused_1 = 0;
  // Only start moving after the given number of packets has accumulated in the
  // command buffer. Corresponds to the $STMO.$START_MOVE system variable.
  intrinsic::icon::BigEndian<uint32_t> start_move = 1;
  intrinsic::icon::BigEndian<uint32_t> unused_2 = 0;
  intrinsic::icon::BigEndian<CartesianPositionReference> rob_status_use_tcp =
      CartesianPositionReference::kFacePlatePosition;
};

// Status output start packet for the auto-clamping Stream Motion protocol.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED AutoClampedStatusOutputStartPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kAutoClampedStatusOutputStart;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
};

// Command packet for the auto-clamping Stream Motion protocol.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED AutoClampedCommandPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kAutoClampedCommand;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  LastCommand is_last_command = LastCommand::kFalse;
  // Before switching this value from 1 to 0, set 1 to last data to finish the
  // motion control correctly.
  MotionControl do_motion_control = MotionControl::kMotionAndIo;
  // The value of this padding is actually important: If this flag is set to 0
  // the robot starts drifting. See b/497041584 for details.
  intrinsic::icon::BigEndian<uint16_t> unused{0xFFFF};
  std::array<intrinsic::icon::BigEndian<double>, kMaxAxisNumber> command{};
  // Data is stored in little endian. The layout depends on the configured I/Os.
  IoBuffer io_command{};
};

// Status packet for the auto-clamping Stream Motion protocol. For all
// undocumented fields refer to the documentation on the strict Stream Motion
// protocol status packet.
// robot -> IPC
struct ABSL_ATTRIBUTE_PACKED AutoClampedStatusPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kAutoClampedStatus;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  uint8_t status = 0;
  // An additional status message. Refer to packet_utils on how to parse it.
  uint8_t robot_status = 0;
  // The contact stop status for collaborative robots.
  ContactStopStatus contact_stop_status = ContactStopStatus::kNonCollaborative;
  uint8_t unused = 0;
  intrinsic::icon::BigEndian<uint32_t> time_stamp = 0;
  std::array<intrinsic::icon::BigEndian<float>, 9> cartesian_position{};
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber> joint_angles{};
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber>
      motor_current_values{};
  // Safety scale for collaborative speed.
  intrinsic::icon::BigEndian<float> safety_scale = 1.0f;
  // Data is stored in little endian. The layout depends on the configured I/Os.
  IoBuffer io_status{};
};

// Struct used for the GPIO configuration for the auto-clamping Stream Motion
// protocol.
struct ABSL_ATTRIBUTE_PACKED GpioConfiguration {
  intrinsic::icon::BigEndian<GpioCommandTypeAutoClampingProtocol> command_type =
      GpioCommandTypeAutoClampingProtocol::kNone;
  // Depending on the command type set this to the appropriate I/O type of
  // NumRegType.
  intrinsic::icon::BigEndian<GpioTypeAutoClampingProtocol> gpio_type =
      GpioTypeAutoClampingProtocol::kDigitalOutput;
  // 1-based index.
  intrinsic::icon::BigEndian<uint32_t> start = 1;
  // Number of indices.
  intrinsic::icon::BigEndian<uint32_t> length = 0;
};

// Set the GPIO configuration for the auto-clamping Stream Motion protocol.
// IPC -> robot
struct ABSL_ATTRIBUTE_PACKED GpioConfigurationSetRequestPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kGpioConfigurationSet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  std::array<GpioConfiguration, kMaxGpioConfigs> gpio_config{};
};

// Response by the robot to a GPIO configuration command.
// robot -> IPC
// Must be called before the status output start packet is sent.
struct ABSL_ATTRIBUTE_PACKED GpioConfigurationSetResponsePacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kGpioConfigurationSet;
  // Returns 0 in case of success and an error code in case of error (e.g. the
  // packet is sent after the controller already started streaming the status
  // packet).
  intrinsic::icon::BigEndian<uint32_t> result = 0;
  // TODO: The meaning of this field is not officially documented. Add a
  // description once the documentation is officially available.
  intrinsic::icon::BigEndian<uint32_t> process_time_factor = 0;
};

// Status packet containing additional force-torque sensor data. For all
// undocumented fields refer to the documentation on the auto-clamping Stream
// Motion protocol status packet without force.
// robot -> IPC
struct ABSL_ATTRIBUTE_PACKED AutoClampedStatusWithForcePacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kAutoClampedStatusWithForce;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<uint32_t> sequence_no = 0;
  uint8_t status = 0;
  uint8_t robot_status = 0;
  ContactStopStatus contact_stop_status = ContactStopStatus::kNonCollaborative;
  uint8_t unused = 0;
  intrinsic::icon::BigEndian<uint32_t> time_stamp = 0;
  std::array<intrinsic::icon::BigEndian<float>, 9> cartesian_position{};
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber> joint_angles{};
  std::array<intrinsic::icon::BigEndian<float>, kMaxAxisNumber>
      motor_current_values{};
  intrinsic::icon::BigEndian<float> safety_scale = 1.0f;
  // Force-torque sensor values.
  // Forces (x,y,z) in [N].
  std::array<intrinsic::icon::BigEndian<float>, 3> end_effector_force{};
  // Torques (x,y,z) in [Nm].
  std::array<intrinsic::icon::BigEndian<float>, 3> end_effector_torque{};
  intrinsic::icon::BigEndian<ForceSensorType> force_sensor_type =
      ForceSensorType::kUnavailable;
  // Data is stored in little endian. The layout depends on the configured I/Os.
  IoBuffer io_status{};
};

// Configure the force-torque sensor.
// IPC <-> robot
struct ABSL_ATTRIBUTE_PACKED ForceSensorConfigurationSetPacket {
  intrinsic::icon::BigEndian<PacketType> pkt_type =
      PacketType::kForceSensorConfigurationSet;
  intrinsic::icon::BigEndian<ProtocolVersion> version =
      ProtocolVersion::kVersion3;
  intrinsic::icon::BigEndian<ForceSensorReset> reset =
      ForceSensorReset::kDoNothing;
  intrinsic::icon::BigEndian<ForceSensorType> force_sensor_type =
      ForceSensorType::kUnavailable;
};

// LINT.ThenChange(
//  //intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion/fanuc_stream_motion_dissector.lua
// )

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_PACKETS_H_
