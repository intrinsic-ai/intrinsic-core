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

#include "intrinsic/icon/hardware_modules/fanuc/testing/strict_protocol_fake_stream_motion_server.h"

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

absl::StatusOr<std::unique_ptr<StrictProtocolFakeStreamMotionServer>>
StrictProtocolFakeStreamMotionServer::Create(const Config& config) {
  INTR_RETURN_IF_ERROR(ValidateConfig(config));
  auto server =
      absl::WrapUnique(new StrictProtocolFakeStreamMotionServer(config));
  INTR_RETURN_IF_ERROR(server->Connect());
  return server;
}

StrictProtocolFakeStreamMotionServer::StrictProtocolFakeStreamMotionServer(
    const Config& config)
    : FakeStreamMotionServer(config) {}

StrictProtocolFakeStreamMotionServer::~StrictProtocolFakeStreamMotionServer() {
  // Stop the server thread before tearing down derived state and vtable;
  // `ServerLoop()` dispatches virtual packet handlers (e.g.
  // `SendStatusResponse()`), so waiting for `~FakeStreamMotionServer()` would
  // risk calling pure-virtual methods during destruction.
  Stop().IgnoreError();
}

std::array<double, stream_motion::kMaxAxisNumber>
StrictProtocolFakeStreamMotionServer::GetFanucJointPositions() const {
  std::array<double, stream_motion::kMaxAxisNumber> joint_positions;
  {
    absl::MutexLock lock(&joint_positions_mutex_);
    joint_positions = joint_positions_;
  }
  for (auto& jp : joint_positions) {
    jp = intrinsic::RadToDeg(jp);
  }
  joint_positions[2] = stream_motion::ConvertCoupledJoint2And3ToFanuc(
      joint_positions[1], joint_positions[2]);
  return joint_positions;
}

stream_motion::StrictStatusPacket
StrictProtocolFakeStreamMotionServer::CreateStatusResponsePacket(
    stream_motion::Status status) {
  stream_motion::StrictStatusPacket status_response;
  status_response.pkt_type = stream_motion::PacketType::kStrictStatus;
  status_response.version = stream_motion::ProtocolVersion::kVersion1;
  status_response.status = CreateStatusByte(status);
  // TODO: Fake IOs.
  status_response.read_io_value = 0;
  const uint32_t sequence_number = GetSequenceNumber();
  status_response.time_stamp = ComputeStatusTimestampMs(sequence_number);
  status_response.sequence_no = sequence_number;
  IncrementSequenceNumber();
  const std::array<double, stream_motion::kMaxAxisNumber>
      fanuc_joint_positions = GetFanucJointPositions();
  for (size_t i = 0; i < fanuc_joint_positions.size(); ++i) {
    status_response.joint_angles[i] =
        static_cast<float>(fanuc_joint_positions[i]);
  }
  return status_response;
}

absl::Status StrictProtocolFakeStreamMotionServer::SendStatusResponse(
    stream_motion::Status status) {
  const auto response = CreateStatusResponsePacket(status);
  return server_.SendPacket(response);
}

absl::Status
StrictProtocolFakeStreamMotionServer::HandleStrictStatusOutputStart(
    const stream_motion::StrictStatusOutputStartPacket& request) {
  return StartStatusOutput();
}

absl::Status StrictProtocolFakeStreamMotionServer::HandleCurrentCommandPosition(
    const stream_motion::CurrentCommandPositionRequestPacket& packet) {
  stream_motion::CurrentCommandPositionResponsePacket response;
  const std::array<double, stream_motion::kMaxAxisNumber>
      fanuc_joint_positions = GetFanucJointPositions();
  for (size_t i = 0; i < fanuc_joint_positions.size(); ++i) {
    response.joint_angles[i] = static_cast<float>(fanuc_joint_positions[i]);
  }
  return server_.SendPacket(response);
}

absl::Status
StrictProtocolFakeStreamMotionServer::HandleStrictCommandDoublePrecision(
    const stream_motion::StrictCommandDoublePrecisionPacket& command_packet) {
  if (const absl::Status status = CheckAndUpdateCommandSequenceNumber(
          command_packet.sequence_no.Load());
      !status.ok()) {
    LOG_EVERY_N_SEC(ERROR, 5) << status.message();
  }
  std::array<double, stream_motion::kMaxAxisNumber> new_positions{};
  for (size_t i = 0; i < config_.num_dof; ++i) {
    new_positions[i] = intrinsic::DegToRad(command_packet.command[i].Load());
  }
  new_positions[2] = stream_motion::ConvertCoupledJoint2And3FromFanuc(
      new_positions[1], new_positions[2]);
  bool position_changed = false;
  {
    absl::MutexLock lock(&joint_positions_mutex_);
    for (size_t i = 0; i < config_.num_dof; ++i) {
      if (std::abs(new_positions[i] - joint_positions_[i]) > 1e-6) {
        position_changed = true;
      }
      joint_positions_[i] = new_positions[i];
    }
  }
  UpdateCommandStatus(position_changed, command_packet.is_last_command);
  return absl::OkStatus();
}

}  // namespace fanuc
