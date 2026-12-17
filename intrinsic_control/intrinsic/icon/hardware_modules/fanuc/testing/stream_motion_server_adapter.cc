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

#include "intrinsic/icon/hardware_modules/fanuc/testing/stream_motion_server_adapter.h"

#include <cstdint>
#include <optional>
#include <utility>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_types.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"

namespace fanuc::stream_motion {

StreamMotionServerAdapter::StreamMotionServerAdapter(
    const absl::string_view local_host, const uint16_t local_port,
    const absl::Duration timeout)
    : server_{local_host, local_port}, timeout_(timeout) {
  buffer_.resize(kMaxPacketSize);
}

absl::Status StreamMotionServerAdapter::HandleRequest(
    const std::optional<absl::Duration> timeout) {
  INTR_ASSIGN_OR_RETURN(
      const auto received_size,
      server_.Receive(absl::MakeSpan(buffer_), timeout.value_or(timeout_)));
  return HandlePacket(buffer_, received_size);
}

absl::Status StreamMotionServerAdapter::HandlePacket(
    absl::Span<const uint8_t> buffer, const int64_t received_size) {
  INTRINSIC_RT_ASSIGN_OR_RETURN(auto const packet_type,
                                ParsePacketType(buffer, received_size));
  const auto packet_type_id{
      static_cast<std::underlying_type_t<PacketType>>(packet_type)};
  // Dispatch parsed packet to correct implementation.
  switch (packet_type) {
    case PacketType::kStrictStatus: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<StrictStatusOutputStartPacket>(buffer, received_size));
      return HandleStrictStatusOutputStart(packet);
    }
    case PacketType::kStrictCommandSinglePrecision: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<StrictCommandSinglePrecisionPacket>(
                                 buffer, received_size));
      return HandleStrictCommandSinglePrecision(packet);
    }
    case PacketType::kStatusOutputStop: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<StatusOutputStopPacket>(buffer, received_size));
      return HandleStatusOutputStop(packet);
    }
    case PacketType::kLimitsGet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<LimitsGetRequestPacket>(buffer, received_size));
      return HandleLimitsGet(packet);
    }
    case PacketType::kCurrentCommandPosition: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<CurrentCommandPositionRequestPacket>(
                                 buffer, received_size));
      return HandleCurrentCommandPosition(packet);
    }
    case PacketType::kStrictCommandDoublePrecision: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<StrictCommandDoublePrecisionPacket>(
                                 buffer, received_size));
      return HandleStrictCommandDoublePrecision(packet);
    }
    case PacketType::kVersionNumberGet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<VersionNumberGetPacket>(buffer, received_size));
      return HandleVersionNumberGet(packet);
    }
    case PacketType::kControllerConfigurationGet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<ControllerConfigurationGetPacket>(buffer, received_size));
      return HandleControllerConfigurationGet(packet);
    }
    case PacketType::kControllerConfigurationSet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<ControllerConfigurationSetPacket>(buffer, received_size));
      return HandleControllerConfigurationSet(packet);
    }
    case PacketType::kAutoClampedStatusOutputStart: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<AutoClampedStatusOutputStartPacket>(
                                 buffer, received_size));
      return HandleAutoClampedStatusOutputStart(packet);
    }
    case PacketType::kAutoClampedCommand: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet,
          ParsePacket<AutoClampedCommandPacket>(buffer, received_size));
      return HandleAutoClampedCommand(packet);
    }
    case PacketType::kGpioConfigurationSet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<GpioConfigurationSetRequestPacket>(
                                 buffer, received_size));
      return HandleGpioConfigurationSet(packet);
    }
    case PacketType::kForceSensorConfigurationSet: {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          auto const packet, ParsePacket<ForceSensorConfigurationSetPacket>(
                                 buffer, received_size));
      return HandleForceSensorConfigurationSet(packet);
    }
    default:
      return absl::InternalError(
          absl::StrCat("Unsupported packet type: ", packet_type_id));
  }
}
}  // namespace fanuc::stream_motion
