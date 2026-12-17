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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_STREAM_MOTION_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_STREAM_MOTION_SERVER_H_

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/stream_motion_server_adapter.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"

namespace fanuc {

// Base class for a fake server that mimics the Fanuc Stream Motion protocol for
// testing. It replies to incoming UDP packets based on their type.
// Supports only joint position commands, not Cartesian commands.
// Protocol-specific packet handlers are implemented in derived classes.
class FakeStreamMotionServer : public stream_motion::StreamMotionServerAdapter {
 public:
  // Convenience function to create a set of limits for the given number of
  // degrees of freedom. The limits are linearly interpolated between the given
  // min and max limits. All dof have the same limits.
  // This function is only for testing purposes since the real robot has
  // different limits for different joints.
  static std::array<intrinsic::JointLimits,
                    fanuc::stream_motion::kNumLimitValues>
  MakeLimits(size_t num_dof, double min_vel = 1000, double min_acc = 1000,
             double min_jerk = 1000, double max_vel = 2000,
             double max_acc = 2000, double max_jerk = 2000);

  struct Config {
    // The IP address of the host. Must be an IPv4 address.
    std::string host_ip;
    // The port on which the server will listen.
    uint16_t port;
    // The number of degrees of freedom.
    size_t num_dof = 6;
    // The control frequency in Hz. This is the rate at which the server
    // expects to receive command packets.
    double control_frequency_hz = 250;
    // The limits for the robot. These are returned to the client upon
    // request.
    stream_motion::Limits limits = {
        .zero_payload_limits = MakeLimits(num_dof),
        .max_payload_limits = MakeLimits(num_dof),
        .max_tcp_speed = 4000.0,
    };
    // The timeout for receiving a command packet while commands are expected.
    // If no command packet arrives within this duration, the server logs a
    // receive-timeout message and resets command-tracking state; periodic
    // telemetry continues.
    absl::Duration receive_timeout = absl::Seconds(1);
  };

  // Stops the server thread and closes the socket.
  ~FakeStreamMotionServer() override;

  const Config& GetConfig() const { return config_; }

  // Returns the joint positions in Fanuc convention (degrees; coupled joints
  // for strict protocol, decoupled joints for auto-clamping protocol).
  virtual std::array<double, stream_motion::kMaxAxisNumber>
  GetFanucJointPositions() const = 0;

  // Returns the joint positions in Flowstate convention (radians, independent
  // joints) for the configured `num_dof` joints.
  std::vector<double> GetFlowstateJointPositions() const {
    absl::MutexLock lock(&joint_positions_mutex_);
    return std::vector<double>(joint_positions_.begin(),
                               joint_positions_.begin() + config_.num_dof);
  }

  // Starts the server asynchronously in a new thread.
  // Returns an error if the server is already running.
  absl::Status Start();

  // Stops the server by stopping and joining the server thread.
  absl::Status Stop();

  // Activates the Stream Motion mode. The server will start sending status
  // packets.
  void StartStreamMotion() { stream_motion_active_ = true; }

  // Deactivates the Stream Motion mode. The server will stop sending status
  // packets.
  void StopStreamMotion() { stream_motion_active_ = false; }

  absl::Status HandleStatusOutputStop(
      const stream_motion::StatusOutputStopPacket& request) override;

  absl::Status HandleLimitsGet(
      const stream_motion::LimitsGetRequestPacket& request) override;

 protected:
  // Validates `config` before constructing or connecting a server.
  static absl::Status ValidateConfig(const Config& config);

  explicit FakeStreamMotionServer(const Config& config);

  // Main loop for the server thread.
  void ServerLoop(intrinsic::StopToken& stop);

  // Starts periodic status output, resets sequence and command tracking state,
  // and immediately sends the initial status packet.
  absl::Status StartStatusOutput();

  // Updates command-tracking state and pending cycle status for a received
  // motion command and handles `is_last_command`.
  void UpdateCommandStatus(bool position_changed,
                           stream_motion::LastCommand is_last_command);

  // Stops Stream Motion and stops expecting commands if `is_last_command` is
  // `LastCommand::kTrue`.
  void HandleLastCommandFlag(stream_motion::LastCommand is_last_command);

  // Returns the current status packet sequence number.
  uint32_t GetSequenceNumber() const { return sequence_number_; }

  // Increments the status packet sequence number.
  void IncrementSequenceNumber() { ++sequence_number_; }

  // Resets the status packet sequence number to 1.
  void ResetSequenceNumber() { sequence_number_ = 1; }

  // Computes the status packet timestamp in milliseconds for the given
  // `sequence_number` based on the configured control frequency.
  uint32_t ComputeStatusTimestampMs(uint32_t sequence_number) const;

  // Creates the 8-bit status field from `status`, setting the active and
  // `SYSRDY` bits.
  uint8_t CreateStatusByte(
      stream_motion::Status status = stream_motion::Status()) const;

  // Checks the sequence number of a received command packet against the
  // expected sequential value and updates the tracked sequence number.
  // Returns an InvalidArgumentError if the sequence number does not match the
  // expected value.
  absl::Status CheckAndUpdateCommandSequenceNumber(uint32_t sequence_no);

  // Sends a protocol-specific status response packet with the given `status`.
  virtual absl::Status SendStatusResponse(
      stream_motion::Status status = stream_motion::Status()) = 0;

  Config config_;
  // True while the Stream Motion program is active on the fake controller
  // (controls bit 0, `IsWaitingForCommandPacket`, in outgoing status packets).
  std::atomic<bool> stream_motion_active_ = false;
  // True after a status-output-start packet has been received and before a
  // status-output-stop packet is received.
  std::atomic<bool> status_output_started_ = false;
  mutable absl::Mutex joint_positions_mutex_;
  // Stored in Flowstate convention (radians, independent joints). Unused
  // extended-axis entries beyond `config_.num_dof` remain zero-initialized.
  std::array<double, stream_motion::kMaxAxisNumber> joint_positions_
      ABSL_GUARDED_BY(joint_positions_mutex_){};

 private:
  // Returns the nominal control cycle duration computed from
  // `config_.control_frequency_hz`.
  absl::Duration CycleDuration() const;

  // Clears the per-cycle command-received and position-changed flags used for
  // the next outgoing status packet.
  void ResetPendingCycleStatus();

  uint32_t sequence_number_ = 1;
  intrinsic::InvalidUntilSet<uint32_t> previous_command_sequence_number_;
  absl::Time next_status_send_time_ = absl::InfinitePast();
  absl::Time last_command_received_time_ = absl::InfinitePast();
  // True after a motion command arrives until `is_last_command`, stop,
  // restart, or a receive timeout ends the active command stream.
  bool expecting_commands_ = false;
  bool command_received_this_cycle_ = false;
  bool position_changed_this_cycle_ = false;
  intrinsic::Thread server_thread_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_STREAM_MOTION_SERVER_H_
