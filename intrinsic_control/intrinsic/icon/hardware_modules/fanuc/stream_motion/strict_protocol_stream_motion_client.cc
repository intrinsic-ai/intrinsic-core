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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/strict_protocol_stream_motion_client.h"

#include <optional>

#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/strict_protocol_adio_manager.h"
#include "intrinsic/icon/utils/byte_order.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"

namespace fanuc::stream_motion {

absl::StatusOr<std::unique_ptr<StrictProtocolStreamMotionClient>>
StrictProtocolStreamMotionClient::Create(const std::string& controller_ip,
                                         uint16_t port,
                                         const absl::Duration& timeout) {
  auto stream_motion_client{std::make_unique<StrictProtocolStreamMotionClient>(
      controller_ip, port, timeout)};
  INTR_RETURN_IF_ERROR(stream_motion_client->Connect());
  return stream_motion_client;
}

absl::StatusOr<AdioManagerInterface*>
StrictProtocolStreamMotionClient::CreateAdioManager(
    intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
    const intrinsic_proto::icon::FanucConfig& fanuc_config,
    const AdioCycleConfig& cycle_config) {
  INTR_ASSIGN_OR_RETURN(strict_adio_manager_,
                        StrictProtocolAdioManager::Create(
                            interface_registry, fanuc_config, cycle_config));
  return strict_adio_manager_.get();
}

intrinsic::icon::RealtimeStatus
StrictProtocolStreamMotionClient::StartCommunication() {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  constexpr StrictStatusOutputStartPacket start_packet;
  return udp_client_.SendPacket(start_packet);
}

intrinsic::icon::RealtimeStatus
StrictProtocolStreamMotionClient::StopCommunication() {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  constexpr StatusOutputStopPacket stop_packet;
  return udp_client_.SendPacket(stop_packet);
}

intrinsic::icon::RealtimeStatus StrictProtocolStreamMotionClient::WriteCommand(
    const GeneralizedCommand& command) {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  StrictCommandDoublePrecisionPacket command_packet;
  command_packet.sequence_no = command_packet_sequence_number_;
  command_packet.is_last_command =
      command.is_last_command ? LastCommand::kTrue : LastCommand::kFalse;

  if (strict_adio_manager_ != nullptr) {
    INTRINSIC_RT_RETURN_IF_ERROR(
        strict_adio_manager_->SetOutputs(command_packet));
    INTRINSIC_RT_RETURN_IF_ERROR(
        strict_adio_manager_->RequestInputs(command_packet));
  }

  INTRINSIC_RT_RETURN_IF_ERROR(
      CopyJointAnglesToFanuc(absl::MakeConstSpan(command.command),
                             absl::MakeSpan(command_packet.command)));
  IncrementCommandPacketSequenceNumber();
  return udp_client_.SendPacket(command_packet);
}

intrinsic::icon::RealtimeStatusOr<GeneralizedStatus>
StrictProtocolStreamMotionClient::ReadStatus(
    const bool read_ios, const bool check_for_stale_data,
    std::optional<absl::Time>& receive_time) {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  const auto start_time{absl::Now()};
  while (true) {
    const auto duration_since_start{absl::Now() - start_time};
    const auto remaining_timeout{
        std::max(timeout_ - duration_since_start, absl::ZeroDuration())};
    std::array<uint8_t, kMaxPacketSize> buffer;
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        const auto received_size,
        udp_client_.Receive(absl::MakeSpan(buffer), remaining_timeout,
                            receive_time));
    INTRINSIC_RT_ASSIGN_OR_RETURN(const auto packet_type,
                                  ParsePacketType(buffer, received_size));
    switch (packet_type) {
      case PacketType::kStrictStatus: {
        INTRINSIC_RT_ASSIGN_OR_RETURN(
            const auto packet,
            ParsePacket<StrictStatusPacket>(buffer, received_size));
        if (read_ios && strict_adio_manager_ != nullptr) {
          INTRINSIC_RT_RETURN_IF_ERROR(
              strict_adio_manager_->ReadInputs(packet, check_for_stale_data));
        }
        return ParseStatus(packet, receive_time);
      }
      case PacketType::kCurrentCommandPosition: {
        // Current command position packets are inserted into a queue and the
        // thread waiting for them is notified.
        INTRINSIC_RT_ASSIGN_OR_RETURN(
            const auto packet,
            ParsePacket<CurrentCommandPositionResponsePacket>(buffer,
                                                              received_size));
        INTRINSIC_RT_ASSIGN_OR_RETURN(const auto current_command_position,
                                      ParseCurrentCommandPosition(packet));
        INTRINSIC_RT_RETURN_IF_ERROR(
            UpdateCurrentCommandPosition(current_command_position));
        continue;
      }
      default: {
        const auto packet_type_id{
            static_cast<std::underlying_type_t<PacketType>>(packet_type)};
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat("Unsupported packet type: ",
                                                    packet_type_id));
      }
    }
  }
}

intrinsic::icon::RealtimeStatusOr<CurrentCommandPosition>
StrictProtocolStreamMotionClient::ReadCurrentCommandPosition(
    const absl::Duration timeout) {
  CurrentCommandPositionRequestPacket request;
  INTRINSIC_RT_RETURN_IF_ERROR(udp_client_.SendPacket(request));

  // The ReadStatus function is responsible for processing the commanded
  // position and adding it to the queue. We wait for it to notify us.
  INTRINSIC_RT_RETURN_IF_ERROR(
      current_command_position_futex_.WaitFor(timeout));
  CurrentCommandPosition* active_buffer{nullptr};
  if (current_command_position_.GetActiveBuffer(&active_buffer) &&
      active_buffer != nullptr) {
    return *active_buffer;
  }
  return intrinsic::icon::InternalError(
      "Failed to read current command position.");
}

intrinsic::icon::RealtimeStatusOr<GeneralizedStatus>
StrictProtocolStreamMotionClient::ParseStatus(
    const StrictStatusPacket& status_packet,
    const std::optional<absl::Time>& receive_time) {
  GeneralizedStatus status;
  status.status = Status{status_packet.status};
  status.time_received = receive_time;
  INTRINSIC_RT_RETURN_IF_ERROR(
      CopyJointAnglesFromFanuc(absl::MakeConstSpan(status_packet.joint_angles),
                               absl::MakeSpan(status.joint_angles)));
  if (!intrinsic::icon::CopyTo(
          absl::MakeConstSpan(status_packet.motor_current_values),
          absl::MakeSpan(status.motor_current_values))) {
    return intrinsic::icon::InternalError(
        "Failed to copy motor current values.");
  }
  return status;
}

intrinsic::icon::RealtimeStatusOr<CurrentCommandPosition>
StrictProtocolStreamMotionClient::ParseCurrentCommandPosition(
    const CurrentCommandPositionResponsePacket& response) {
  CurrentCommandPosition current_command_position;
  INTRINSIC_RT_RETURN_IF_ERROR(CopyJointAnglesFromFanuc(
      absl::MakeConstSpan(response.joint_angles),
      absl::MakeSpan(current_command_position.joint_angles)));
  return current_command_position;
}

}  // namespace fanuc::stream_motion
