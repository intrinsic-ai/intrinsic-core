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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/auto_clamping_protocol_stream_motion_client.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>

#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/auto_clamping_protocol_adio_manager.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/byte_order.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/math/units.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc::stream_motion {

// Timeout for initializing the I/Os.
constexpr absl::Duration kInitializeIosTimeout{absl::Seconds(1)};

absl::StatusOr<std::unique_ptr<AutoClampingProtocolStreamMotionClient>>
AutoClampingProtocolStreamMotionClient::Create(const std::string& controller_ip,
                                               uint16_t port,
                                               const absl::Duration& timeout) {
  auto stream_motion_client{
      std::make_unique<AutoClampingProtocolStreamMotionClient>(controller_ip,
                                                               port, timeout)};
  INTR_RETURN_IF_ERROR(stream_motion_client->Connect());
  return stream_motion_client;
}

absl::StatusOr<AdioManagerInterface*>
AutoClampingProtocolStreamMotionClient::CreateAdioManager(
    intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
    const intrinsic_proto::icon::FanucConfig& fanuc_config,
    [[maybe_unused]] const AdioCycleConfig& cycle_config) {
  INTR_ASSIGN_OR_RETURN(auto_clamping_adio_manager_,
                        AutoClampingProtocolAdioManager::Create(
                            interface_registry, fanuc_config));
  return auto_clamping_adio_manager_.get();
}

absl::Status AutoClampingProtocolStreamMotionClient::InitializeIos() {
  if (auto_clamping_adio_manager_ == nullptr) {
    return absl::InternalError(
        "ADIO manager not initialized. Initialize the ADIO manager using "
        "CreateAdioManager first.");
  }
  INTR_ASSIGN_OR_RETURN(
      const auto gpio_config,
      auto_clamping_adio_manager_->GenerateGpioConfiguration());

  // Return early in case no IOs have been configurated.
  if (std::all_of(gpio_config.begin(), gpio_config.end(),
                  [](const auto& config) {
                    return config.command_type ==
                           GpioCommandTypeAutoClampingProtocol::kNone;
                  })) {
    return absl::OkStatus();
  }
  GpioConfigurationSetRequestPacket request;
  if (version_.has_value()) {
    request.version = version_.value();
  }
  request.gpio_config = gpio_config;

  INTR_RETURN_IF_ERROR(udp_client_.SendPacket(request));

  std::array<uint8_t, kMaxPacketSize> buffer;
  std::optional<absl::Time> receive_time;
  INTR_ASSIGN_OR_RETURN(
      const auto received_size,
      udp_client_.Receive(absl::MakeSpan(buffer), kInitializeIosTimeout,
                          receive_time));
  INTR_ASSIGN_OR_RETURN(
      auto const response,
      ParsePacket<GpioConfigurationSetResponsePacket>(buffer, received_size));

  if (response.result.Load() != 0) {
    return absl::InternalError(
        absl::StrCat("Controller rejected GPIO configuration with error code: ",
                     response.result.Load()));
  }
  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus
AutoClampingProtocolStreamMotionClient::ConfigureForceSensor(
    ForceSensorType sensor_type, ForceSensorReset reset) {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  ForceSensorConfigurationSetPacket request;
  // Do not overwrite with `version_`: R-50iA expects ProtocolVersion::kVersion3
  // for packet 205 even when the session runs on kVersion4 (packets 200/204).
  request.reset = reset;
  request.force_sensor_type = sensor_type;
  return udp_client_.SendPacket(request);
}

intrinsic::icon::RealtimeStatus
AutoClampingProtocolStreamMotionClient::StartCommunication() {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  AutoClampedStatusOutputStartPacket start_packet;
  if (version_.has_value()) {
    start_packet.version = version_.value();
  }
  return udp_client_.SendPacket(start_packet);
}

intrinsic::icon::RealtimeStatus
AutoClampingProtocolStreamMotionClient::StopCommunication() {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  StatusOutputStopPacket stop_packet;
  if (version_.has_value()) {
    stop_packet.version = version_.value();
  }
  return udp_client_.SendPacket(stop_packet);
}

intrinsic::icon::RealtimeStatus
AutoClampingProtocolStreamMotionClient::WriteCommand(
    const GeneralizedCommand& command) {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  AutoClampedCommandPacket command_packet;
  if (version_.has_value()) {
    command_packet.version = version_.value();
  }
  command_packet.sequence_no = command_packet_sequence_number_;
  command_packet.is_last_command =
      command.is_last_command ? LastCommand::kTrue : LastCommand::kFalse;
  command_packet.do_motion_control = command.do_motion_control
                                         ? MotionControl::kMotionAndIo
                                         : MotionControl::kIo;
  if (!intrinsic::icon::CopyTo(absl::MakeConstSpan(command.command),
                               absl::MakeSpan(command_packet.command))) {
    return intrinsic::icon::InternalError("Failed to copy command.");
  }
  // In this case the joint angles are already decoupled, we just need to
  // convert them to degrees.
  for (auto& angle : command_packet.command) {
    angle = intrinsic::RadToDeg(angle.Load());
  }

  // Make sure that io_command is cleared.
  std::fill(std::begin(command_packet.io_command),
            std::end(command_packet.io_command), 0);

  if (auto_clamping_adio_manager_ != nullptr) {
    INTRINSIC_RT_RETURN_IF_ERROR(
        auto_clamping_adio_manager_->SetOutputs(command_packet.io_command));
  }

  IncrementCommandPacketSequenceNumber();
  return udp_client_.SendPacket(command_packet);
}

intrinsic::icon::RealtimeStatusOr<GeneralizedStatus>
AutoClampingProtocolStreamMotionClient::ReadStatus(
    const bool read_ios, const bool check_for_stale_data,
    std::optional<absl::Time>& receive_time) {
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());
  std::array<uint8_t, kMaxPacketSize> buffer;
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const auto received_size,
      udp_client_.Receive(absl::MakeSpan(buffer), timeout_, receive_time));
  INTRINSIC_RT_ASSIGN_OR_RETURN(auto const packet_type,
                                ParsePacketType(buffer, received_size));
  switch (packet_type) {
    case PacketType::kAutoClampedStatus: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<AutoClampedStatusPacket>(buffer, received_size));
      if (read_ios && auto_clamping_adio_manager_ != nullptr) {
        INTRINSIC_RT_RETURN_IF_ERROR(
            auto_clamping_adio_manager_->ReadInputs(packet.io_status));
      }
      return ParseStatus(packet, receive_time);
    }
    case PacketType::kAutoClampedStatusWithForce: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<AutoClampedStatusWithForcePacket>(buffer, received_size));
      if (read_ios && auto_clamping_adio_manager_ != nullptr) {
        INTRINSIC_RT_RETURN_IF_ERROR(
            auto_clamping_adio_manager_->ReadInputs(packet.io_status));
      }
      return ParseStatus(packet, receive_time);
    }
    default:
      const auto packet_type_id{
          static_cast<std::underlying_type_t<PacketType>>(packet_type)};
      return intrinsic::icon::InternalError(
          intrinsic::icon::RealtimeStatus::StrCat("Unsupported packet type: ",
                                                  packet_type_id));
  }
}

intrinsic::icon::RealtimeStatusOr<CurrentCommandPosition>
AutoClampingProtocolStreamMotionClient::ReadCurrentCommandPosition(
    const absl::Duration timeout) {
  return intrinsic::icon::UnimplementedError(
      "Reading command position is not supported by this client.");
}

intrinsic::icon::RealtimeStatusOr<GeneralizedStatus>
AutoClampingProtocolStreamMotionClient::ParseStatus(
    const AutoClampedStatusPacket& status_packet,
    const std::optional<absl::Time>& receive_time) {
  GeneralizedStatus status;
  status.status = Status{status_packet.status};
  status.robot_status = RobotStatus{status_packet.robot_status};
  status.contact_stop_status = status_packet.contact_stop_status;
  status.time_received = receive_time;
  // The joint angles are already decoupled, we just have to convert them to
  // degrees.
  if (!intrinsic::icon::CopyTo(absl::MakeConstSpan(status_packet.joint_angles),
                               absl::MakeSpan(status.joint_angles))) {
    return intrinsic::icon::InternalError("Failed to copy joint angles.");
  }
  for (auto& angle : status.joint_angles) {
    angle = intrinsic::DegToRad(angle);
  }
  if (!intrinsic::icon::CopyTo(
          absl::MakeConstSpan(status_packet.motor_current_values),
          absl::MakeSpan(status.motor_current_values))) {
    return intrinsic::icon::InternalError(
        "Failed to copy motor current values.");
  }
  status.safety_scale = status_packet.safety_scale.Load();
  return status;
}

intrinsic::icon::RealtimeStatusOr<GeneralizedStatus>
AutoClampingProtocolStreamMotionClient::ParseStatus(
    const AutoClampedStatusWithForcePacket& status_packet,
    const std::optional<absl::Time>& receive_time) {
  GeneralizedStatus status;
  status.status = Status{status_packet.status};
  status.robot_status = RobotStatus{status_packet.robot_status};
  status.contact_stop_status = status_packet.contact_stop_status;
  status.time_received = receive_time;
  if (!intrinsic::icon::CopyTo(absl::MakeConstSpan(status_packet.joint_angles),
                               absl::MakeSpan(status.joint_angles))) {
    return intrinsic::icon::InternalError("Failed to copy joint angles.");
  }
  // The joint angles for this command are already decoupled.
  for (auto& angle : status.joint_angles) {
    angle = intrinsic::DegToRad(angle);
  }
  if (!intrinsic::icon::CopyTo(
          absl::MakeConstSpan(status_packet.motor_current_values),
          absl::MakeSpan(status.motor_current_values))) {
    return intrinsic::icon::InternalError(
        "Failed to copy motor current values.");
  }
  status.safety_scale = status_packet.safety_scale.Load();

  std::array<float, 3> end_effector_force;
  if (!intrinsic::icon::CopyTo(
          absl::MakeConstSpan(status_packet.end_effector_force),
          absl::MakeSpan(end_effector_force))) {
    return intrinsic::icon::InternalError(
        "Failed to copy end-effector forces.");
  }
  status.end_effector_force = end_effector_force;

  std::array<float, 3> end_effector_torque;
  if (!intrinsic::icon::CopyTo(
          absl::MakeConstSpan(status_packet.end_effector_torque),
          absl::MakeSpan(end_effector_torque))) {
    return intrinsic::icon::InternalError(
        "Failed to copy end-effector torques.");
  }
  status.end_effector_torque = end_effector_torque;
  status.force_sensor_type = status_packet.force_sensor_type.Load();
  return status;
}

}  // namespace fanuc::stream_motion
