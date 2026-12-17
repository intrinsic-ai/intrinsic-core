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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"

#include <cstdlib>
#include <type_traits>

#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/math/units.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc::stream_motion {

// Timeout for a single limits table request as well as for querying the
// controller configuration.
constexpr absl::Duration kRequestTimeout{absl::Seconds(1)};

intrinsic::icon::RealtimeStatusOr<LimitsGetResponsePacket>
StreamMotionClientInterface::ReadSingleLimit(const size_t joint,
                                             const LimitType limit_type) {
  if (joint < 1 || joint > kMaxAxisNumber) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Joint number must be between 1 and ", kMaxAxisNumber, " but was ",
            joint));
  }
  INTRINSIC_RT_RETURN_IF_ERROR(IsConnected());

  LimitsGetRequestPacket request;
  if (version_.has_value()) {
    request.version = version_.value();
  }
  request.axis_number = joint;
  request.limit_type = limit_type;
  INTRINSIC_RT_RETURN_IF_ERROR(udp_client_.SendPacket(request));
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const auto response,
      udp_client_.ReceivePacket<LimitsGetResponsePacket>(kRequestTimeout));

  if (response.axis_number != joint) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Received limits axis number (", response.axis_number.Load(),
            ") does not match requested axis number (", joint, ")"));
  }
  if (response.limit_type != limit_type) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Received limit type (",
            static_cast<std::underlying_type_t<LimitType>>(
                response.limit_type.Load()),
            ") does not match requested limit type (",
            static_cast<std::underlying_type_t<LimitType>>(
                request.limit_type.Load()),
            ")"));
  }
  return response;
}

intrinsic::icon::RealtimeStatusOr<Limits>
StreamMotionClientInterface::ReadLimits(const size_t num_joints) {
  Limits limits;
  for (size_t l = 0; l < kNumLimitValues; ++l) {
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        limits.zero_payload_limits[l],
        intrinsic::JointLimits::Unlimited(num_joints));
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        limits.max_payload_limits[l],
        intrinsic::JointLimits::Unlimited(num_joints));
  }

  for (size_t j = 0; j < num_joints; ++j) {
    // Query all limits for the given joint.
    INTRINSIC_RT_ASSIGN_OR_RETURN(const auto velocity_response,
                                  ReadSingleLimit(j + 1, LimitType::kVelocity));
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        const auto acceleration_response,
        ReadSingleLimit(j + 1, LimitType::kAcceleration));
    INTRINSIC_RT_ASSIGN_OR_RETURN(const auto jerk_response,
                                  ReadSingleLimit(j + 1, LimitType::kJerk));

    if (j == 0) {
      // Copy the other information only once.
      limits.check_interval =
          absl::Seconds(velocity_response.intermediate_check_time.Load());
      // Convert mm/s to m/s.
      limits.max_tcp_speed = velocity_response.v_max.Load() / 1000.0;
    }

    for (size_t l = 0; l < kNumLimitValues; ++l) {
      // Copy limits and convert to radians. Convert to double early to minimize
      // rounding errors.
      limits.zero_payload_limits.at(l).max_velocity(j) =
          intrinsic::DegToRad<double>(
              velocity_response.limit_value_no_payload[l].Load());
      limits.max_payload_limits.at(l).max_velocity(j) =
          intrinsic::DegToRad<double>(
              velocity_response.limit_value_max_payload[l].Load());

      limits.zero_payload_limits.at(l).max_acceleration(j) =
          intrinsic::DegToRad<double>(
              acceleration_response.limit_value_no_payload[l].Load());
      limits.max_payload_limits.at(l).max_acceleration(j) =
          intrinsic::DegToRad<double>(
              acceleration_response.limit_value_max_payload[l].Load());

      limits.zero_payload_limits.at(l).max_jerk(j) =
          intrinsic::DegToRad<double>(
              jerk_response.limit_value_no_payload[l].Load());
      limits.max_payload_limits.at(l).max_jerk(j) = intrinsic::DegToRad<double>(
          jerk_response.limit_value_max_payload[l].Load());
    }
  }
  return limits;
}

absl::Status StreamMotionClientInterface::ReadControllerCapabilities() {
  ControllerConfigurationGetPacket request;
  INTR_RETURN_IF_ERROR(udp_client_.SendPacket(request));

  std::array<uint8_t, kMaxPacketSize> buffer;
  std::optional<absl::Time> receive_time;
  INTR_ASSIGN_OR_RETURN(const auto received_size,
                        udp_client_.Receive(absl::MakeSpan(buffer),
                                            kRequestTimeout, receive_time));
  INTR_ASSIGN_OR_RETURN(
      auto const response,
      ParsePacket<ControllerConfigurationGetPacket>(buffer, received_size));
  // Currently we only parse the supported Stream Motion version number and
  // discard the other settings.
  version_ = response.available_version.Load();
  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus
StreamMotionClientInterface::UpdateCurrentCommandPosition(
    const CurrentCommandPosition& current_command_position) {
  CurrentCommandPosition* free_buffer{
      current_command_position_.GetFreeBuffer()};
  if (free_buffer == nullptr) {
    return intrinsic::icon::InternalError(
        "Failed to get free current command position buffer.");
  }
  *free_buffer = current_command_position;
  if (!current_command_position_.CommitFreeBuffer()) {
    return intrinsic::icon::InternalError(
        "Failed to commit current command position buffer.");
  }
  return current_command_position_futex_.Post();
}

}  // namespace fanuc::stream_motion
