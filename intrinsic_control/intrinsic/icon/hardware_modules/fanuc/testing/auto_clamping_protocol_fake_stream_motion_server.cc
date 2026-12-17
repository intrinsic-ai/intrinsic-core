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

#include "intrinsic/icon/hardware_modules/fanuc/testing/auto_clamping_protocol_fake_stream_motion_server.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/math/units.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc {

absl::StatusOr<std::unique_ptr<AutoClampingProtocolFakeStreamMotionServer>>
AutoClampingProtocolFakeStreamMotionServer::Create(const Config& config) {
  INTR_RETURN_IF_ERROR(ValidateConfig(config));
  auto server =
      absl::WrapUnique(new AutoClampingProtocolFakeStreamMotionServer(config));
  INTR_RETURN_IF_ERROR(server->Connect());
  return server;
}

AutoClampingProtocolFakeStreamMotionServer::
    AutoClampingProtocolFakeStreamMotionServer(const Config& config)
    : FakeStreamMotionServer(config) {}

AutoClampingProtocolFakeStreamMotionServer::
    ~AutoClampingProtocolFakeStreamMotionServer() {
  // Stop the server thread before tearing down derived state and vtable;
  // `ServerLoop()` dispatches virtual packet handlers (e.g.
  // `SendStatusResponse()`), so waiting for `~FakeStreamMotionServer()` would
  // risk calling pure-virtual methods during destruction.
  Stop().IgnoreError();
}

std::array<double, stream_motion::kMaxAxisNumber>
AutoClampingProtocolFakeStreamMotionServer::GetFanucJointPositions() const {
  std::array<double, stream_motion::kMaxAxisNumber> joint_positions;
  {
    absl::MutexLock lock(&joint_positions_mutex_);
    joint_positions = joint_positions_;
  }
  // For the auto-clamping Stream Motion protocol, joint angles are already
  // decoupled.
  for (auto& jp : joint_positions) {
    jp = intrinsic::RadToDeg(jp);
  }
  return joint_positions;
}

stream_motion::AutoClampedStatusWithForcePacket
AutoClampingProtocolFakeStreamMotionServer::CreateStatusResponsePacket(
    stream_motion::Status status) {
  // More recent FANUC controller firmwares always send
  // `AutoClampedStatusWithForcePacket` (rather than `AutoClampedStatusPacket`)
  // even when no force-torque sensor is installed or configured, reporting
  // zeroed force/torque readings and `ForceSensorType::kUnavailable`.
  stream_motion::AutoClampedStatusWithForcePacket status_response;
  status_response.pkt_type =
      stream_motion::PacketType::kAutoClampedStatusWithForce;
  status_response.version = stream_motion::ProtocolVersion::kVersion3;
  status_response.status = CreateStatusByte(status);
  // Default robot status: no error, teach pendant disabled, and e-stop
  // released.
  status_response.robot_status = stream_motion::RobotStatus().ToByte();
  status_response.contact_stop_status =
      stream_motion::ContactStopStatus::kNonCollaborative;
  const uint32_t sequence_number = GetSequenceNumber();
  status_response.time_stamp = ComputeStatusTimestampMs(sequence_number);
  status_response.sequence_no = sequence_number;
  IncrementSequenceNumber();
  // Full collaborative speed (1.0 = no safety speed reduction active), matching
  // the packet default.
  status_response.safety_scale = 1.0f;
  // No force-torque sensor is simulated by default, so mark it unavailable and
  // leave the force/torque arrays zero-initialized.
  status_response.force_sensor_type =
      stream_motion::ForceSensorType::kUnavailable;
  // Unused extended-axis entries remain zero-initialized.
  const std::array<double, stream_motion::kMaxAxisNumber>
      fanuc_joint_positions = GetFanucJointPositions();
  for (size_t i = 0; i < fanuc_joint_positions.size(); ++i) {
    status_response.joint_angles[i] =
        static_cast<float>(fanuc_joint_positions[i]);
  }
  // TODO: Fake IOs.
  return status_response;
}

absl::Status AutoClampingProtocolFakeStreamMotionServer::SendStatusResponse(
    stream_motion::Status status) {
  const auto response = CreateStatusResponsePacket(status);
  return server_.SendPacket(response);
}

absl::Status
AutoClampingProtocolFakeStreamMotionServer::HandleControllerConfigurationGet(
    const stream_motion::ControllerConfigurationGetPacket& request) {
  stream_motion::ControllerConfigurationGetPacket response;
  // Echo the request header back to the client.
  response.pkt_type = request.pkt_type;
  response.version = request.version;
  response.sequence_no = request.sequence_no;
  // Stream Motion sampling period in milliseconds, derived from the configured
  // control frequency.
  response.sampling_rate =
      static_cast<uint32_t>(1000.0 / config_.control_frequency_hz);
  // Minimum valid packet buffer size since this fake server applies commands
  // immediately.
  response.start_move = 1;
  response.available_version = stream_motion::ProtocolVersion::kVersion3;
  // This fake server does not populate Cartesian positions.
  response.rob_status_use_tcp =
      stream_motion::CartesianPositionReference::kFacePlatePosition;
  return server_.SendPacket(response);
}

absl::Status
AutoClampingProtocolFakeStreamMotionServer::HandleAutoClampedStatusOutputStart(
    const stream_motion::AutoClampedStatusOutputStartPacket& request) {
  return StartStatusOutput();
}

absl::Status
AutoClampingProtocolFakeStreamMotionServer::HandleAutoClampedCommand(
    const stream_motion::AutoClampedCommandPacket& command_packet) {
  if (const absl::Status status = CheckAndUpdateCommandSequenceNumber(
          command_packet.sequence_no.Load());
      !status.ok()) {
    LOG_EVERY_N_SEC(ERROR, 5) << status.message();
  }
  bool position_changed = false;
  if (command_packet.do_motion_control ==
      stream_motion::MotionControl::kMotionAndIo) {
    absl::MutexLock lock(&joint_positions_mutex_);
    for (size_t i = 0; i < config_.num_dof; ++i) {
      const double new_position =
          intrinsic::DegToRad(command_packet.command[i].Load());
      if (std::abs(new_position - joint_positions_[i]) > 1e-6) {
        position_changed = true;
      }
      joint_positions_[i] = new_position;
    }
  }
  UpdateCommandStatus(position_changed, command_packet.is_last_command);
  return absl::OkStatus();
}

absl::Status
AutoClampingProtocolFakeStreamMotionServer::HandleGpioConfigurationSet(
    const stream_motion::GpioConfigurationSetRequestPacket& request) {
  // TODO: Store GPIO configuration and simulate I/Os.
  stream_motion::GpioConfigurationSetResponsePacket response;
  response.pkt_type = stream_motion::PacketType::kGpioConfigurationSet;
  // Per the protocol, GPIO configuration must be sent before status output
  // starts: return 0 for success, or a non-zero error code (1) if status
  // output has already started.
  response.result = status_output_started_ ? 1 : 0;
  response.process_time_factor = 0;
  return server_.SendPacket(response);
}

}  // namespace fanuc
