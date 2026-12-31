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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_INTERFACE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_INTERFACE_H_

#include <array>
#include <cstddef>
#include <cstring>
#include <optional>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/interprocess/binary_futex.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/icon/utils/udp_server_client.h"
#include "intrinsic/kinematics/types/joint_limits.h"

namespace fanuc::stream_motion {

// These classes are supposed to act as a layer of abstraction in between the
// hardware module and the actual packet types sent to the robot, which might be
// different depending on the version of Stream Motion. The hardware module is
// only interacting with these interface types but not with the packets
// directly. This makes it easier to accomodate updates to Stream Motion.

// Contains all possible status information. Settings which are available on
// only some packages are marked as optional.
// robot -> IPC
struct GeneralizedStatus {
  // Status of the system.
  Status status;
  // Robot status for the new auto-clamping Stream Motion protocol.
  std::optional<RobotStatus> robot_status;
  // Contact stop status for collaborative robots.
  std::optional<ContactStopStatus> contact_stop_status;

  // Unix time when the package was received by kernel.
  std::optional<absl::Time> time_received;

  // Reported joint angle values in [rad].
  std::array<float, kMaxAxisNumber> joint_angles{};
  std::array<float, kMaxAxisNumber> motor_current_values{};

  // Safety scale for auto-clamping Stream Motion protocol.
  std::optional<float> safety_scale;

  // End-effector force and torque measurements as provided by recent versions
  // of the auto-clamping Stream Motion protocol.
  std::optional<std::array<float, 3>> end_effector_force{};
  std::optional<std::array<float, 3>> end_effector_torque{};
  std::optional<ForceSensorType> force_sensor_type{};
};

// Interface for sending commands to the robot.
// IPC -> robot
struct GeneralizedCommand {
  // Signal intention that we do not want to command the robot anymore.
  bool is_last_command;
  // Perform motion control or just update I/Os.
  bool do_motion_control;

  // Reported command values in [rad].
  std::array<double, kMaxAxisNumber> command{};
};

// Interface for reading the limits from the FANUC controller.
// robot -> IPC
struct Limits {
  // Limit tables for velocity, acceleration and jerk in [rad/s], [rad/s**2] and
  // [rad/s**3] at zero and maximum payload for different TCP speeds.
  std::array<intrinsic::JointLimits, kNumLimitValues> zero_payload_limits{};
  std::array<intrinsic::JointLimits, kNumLimitValues> max_payload_limits{};

  // The maximum interval at which the robot controller checks that the command
  // is within the limits.
  absl::Duration check_interval{absl::Seconds(5)};

  // The maximum TCP speed configured on the robot in [m/s]. The speed can be
  // exceeded during motion, but the limits have to be extrapolated from the
  // last two values in the limits array in that case.
  double max_tcp_speed;
};

// Interface for the current command position.
// robot -> IPC
struct CurrentCommandPosition {
  // The current command position. This is the position that should be used
  // instead of the one reported by the status when initiating a motion.
  std::array<float, kMaxAxisNumber> joint_angles{};
};

// Configuration for cycling over I/O blocks (required by strict Stream
// Motion).
struct AdioCycleConfig {
  absl::Duration cycle_duration;
  size_t buffer_size;
};

// Interface class for any FANUC Stream Motion implementation. This class and
// the classes derived from it, own the actual UDP socket.
// Additionally this class contains all the functions that are shared in between
// the different implementations. Once the implementations diverge we will pull
// the functions into the respective derived classes.
class StreamMotionClientInterface {
 public:
  StreamMotionClientInterface(absl::string_view controller_ip, uint16_t port,
                              const absl::Duration& timeout)
      : udp_client_{controller_ip, port},
        timeout_{timeout},
        command_packet_sequence_number_{1} {};

  virtual ~StreamMotionClientInterface() = default;

  // This class is move only.
  StreamMotionClientInterface(const StreamMotionClientInterface& other) =
      delete;
  StreamMotionClientInterface& operator=(
      const StreamMotionClientInterface& other) = delete;
  StreamMotionClientInterface(StreamMotionClientInterface&& other) noexcept;
  StreamMotionClientInterface& operator=(
      StreamMotionClientInterface&& other) noexcept;

  // Open UDP connection. This has to be performed once before communicating
  // with the robot.
  absl::Status Connect() { return udp_client_.Connect(); }

  // Check whether the underlying UDP client has a valid connection.
  intrinsic::icon::RealtimeStatus IsConnected() const {
    if (!udp_client_.IsConnected()) {
      return intrinsic::icon::InternalError("UDP client not connected.");
    }
    return intrinsic::icon::OkStatus();
  }

  // Create an ADIO manager implementation corresponding to this Stream Motion
  // protocol. The interface registry is used to register the digital input and
  // output interfaces. The fanuc_config is used to read IO blocks are
  // configured. The cycle_config determines how long it takes to cycle through
  // all the IO blocks and when an input did not receive an update in time.
  virtual absl::StatusOr<fanuc::AdioManagerInterface*> CreateAdioManager(
      intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
      const intrinsic_proto::icon::FanucConfig& fanuc_config,
      const AdioCycleConfig& cycle_config) = 0;

  // Read the controller capabilities packet and store the retrieved available
  // version number internally. This functionality is only supported on the
  // R-50iA controller and controller software version V9.40P/77 or later for
  // the R-30iB+ controller.
  absl::Status ReadControllerCapabilities();

  // Initializes the I/O configuration. This must be called before starting the
  // communication with the controller.
  virtual absl::Status InitializeIos() { return absl::OkStatus(); }

  // Sends ForceSensorConfigurationSetPacket (packet 205) to select or reset the
  // controller force/torque sensor while Stream Motion is active.
  virtual intrinsic::icon::RealtimeStatus ConfigureForceSensor(
      ForceSensorType sensor_type,
      ForceSensorReset reset = ForceSensorReset::kDoNothing)
      INTRINSIC_CHECK_REALTIME_SAFE {
    return intrinsic::icon::OkStatus();
  }

  // Start the communication with the robot.
  virtual intrinsic::icon::RealtimeStatus StartCommunication()
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Stop the communication with the robot.
  virtual intrinsic::icon::RealtimeStatus StopCommunication()
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Write the supplied command to the robot.
  virtual intrinsic::icon::RealtimeStatus WriteCommand(
      const GeneralizedCommand& command) INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Wait for a status packet from the robot and return its hardware receive
  // time if supported by the network interface.
  // The current command position response has also to be handled by this
  // function and inserted into a queue in case the Stream Motion protocol
  // version supports it.
  //
  // If `read_ios` is true, the configured input status blocks are parsed and
  // updated from the packet's I/O data.
  // If `check_for_stale_data` is true, it checks whether any input block is
  // stale (i.e. has not been updated within the expected cycle threshold).
  // The packet's receive timestamp is written to `receive_time`.
  virtual intrinsic::icon::RealtimeStatusOr<GeneralizedStatus> ReadStatus(
      bool read_ios, bool check_for_stale_data,
      std::optional<absl::Time>& receive_time)
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Increment the sequence number for the command packet.
  void IncrementCommandPacketSequenceNumber() INTRINSIC_CHECK_REALTIME_SAFE {
    ++command_packet_sequence_number_;
    return;
  }

  // Read the system limits from the FANUC controller. This involves multiple
  // consecutive limit requests.
  virtual intrinsic::icon::RealtimeStatusOr<Limits> ReadLimits(
      size_t num_joints) INTRINSIC_CHECK_REALTIME_SAFE;

  // Read the position that the controller is currently tracking. The first
  // command that is sent to the robot must use this position as a start point
  // rather than the last sensed position.
  // The receiving and parsing of this packet has to be handled asynchronously
  // by ReadStatus which will then notify this thread once the response is
  // received. This function will block in the meanwhile. In case ReadStatus is
  // not called or no command position is received, this function will return a
  // timeout error.
  virtual intrinsic::icon::RealtimeStatusOr<CurrentCommandPosition>
  ReadCurrentCommandPosition(const absl::Duration timeout = absl::Seconds(0.5))
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Set a timeout to the underlying UDP requests.
  void SetTimeout(const absl::Duration timeout) { timeout_ = timeout; }

  // Get the currently set timeout for UDP requests.
  absl::Duration GetTimeout() const { return timeout_; }

  // Returns the negotiated Stream Motion protocol version, or std::nullopt if
  // no version has been set/negotiated yet.
  std::optional<ProtocolVersion> GetVersion() const { return version_; }

 protected:
  // Query a single limit for a particular joint and limit type from the
  // control box.
  intrinsic::icon::RealtimeStatusOr<LimitsGetResponsePacket> ReadSingleLimit(
      size_t joint, LimitType limit_type) INTRINSIC_CHECK_REALTIME_SAFE;

  // Update the current command position buffer with a new value and signal to
  // other threads that a new value is available.
  intrinsic::icon::RealtimeStatus UpdateCurrentCommandPosition(
      const CurrentCommandPosition& current_command_position)
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::UdpClient udp_client_;
  absl::Duration timeout_;
  uint32_t command_packet_sequence_number_;
  // Protocol version as negotiated with the robot controller: For controller
  // software version V9.40P/77 and later (R-30iB+) as well as R-50iA only.
  std::optional<ProtocolVersion> version_;
  intrinsic::icon::BinaryFutex current_command_position_futex_;
  intrinsic::AsyncBuffer<CurrentCommandPosition> current_command_position_;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_INTERFACE_H_
