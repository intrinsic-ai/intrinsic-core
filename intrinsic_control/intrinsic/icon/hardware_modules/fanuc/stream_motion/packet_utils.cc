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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"

#include <cstdint>
#include <cstring>

#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace fanuc::stream_motion {

intrinsic::icon::RealtimeStatusOr<PacketHeader> ParseHeader(
    absl::Span<const uint8_t> packet_data, const int64_t received_size) {
  constexpr auto header_size{sizeof(PacketHeader)};
  if (received_size < static_cast<int64_t>(header_size)) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Received packet (", received_size, ") shorter than header size (",
            header_size, ")."));
  }
  if (packet_data.size() < header_size) {
    return intrinsic::icon::InvalidArgumentError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Packet buffer (", packet_data.size(),
            ") shorter than header size (", header_size, ")."));
  }
  PacketHeader header;
  std::memcpy(&header, packet_data.data(), header_size);
  return header;
}

intrinsic::icon::RealtimeStatusOr<PacketType> ParsePacketType(
    absl::Span<const uint8_t> packet_data, const int64_t received_size) {
  INTRINSIC_RT_ASSIGN_OR_RETURN(const auto header,
                                ParseHeader(packet_data, received_size));
  return header.pkt_type.Load();
}

}  // namespace fanuc::stream_motion
