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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STRICT_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STRICT_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_

#include <array>
#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"

namespace fanuc {

// A fake server that mimics the legacy (strict) Fanuc Stream Motion protocol
// for testing. It replies to incoming UDP packets based on their type.
// Supports only joint position commands, not Cartesian commands.
class StrictProtocolFakeStreamMotionServer : public FakeStreamMotionServer {
 public:
  // Creates a new fake Stream Motion server for the strict protocol.
  static absl::StatusOr<std::unique_ptr<StrictProtocolFakeStreamMotionServer>>
  Create(const Config& config);

  // Stops the server thread and closes the socket before tearing down the
  // derived class.
  ~StrictProtocolFakeStreamMotionServer() override;

  // Returns the joint positions in Fanuc convention (degrees, coupled joints).
  std::array<double, stream_motion::kMaxAxisNumber> GetFanucJointPositions()
      const override;

  absl::Status HandleStrictStatusOutputStart(
      const stream_motion::StrictStatusOutputStartPacket& request) override;

  absl::Status HandleCurrentCommandPosition(
      const stream_motion::CurrentCommandPositionRequestPacket& packet)
      override;

  absl::Status HandleStrictCommandDoublePrecision(
      const stream_motion::StrictCommandDoublePrecisionPacket& command_packet)
      override;

 private:
  explicit StrictProtocolFakeStreamMotionServer(const Config& config);

  // Create a status packet with the given `status`.
  stream_motion::StrictStatusPacket CreateStatusResponsePacket(
      stream_motion::Status status = stream_motion::Status());

  absl::Status SendStatusResponse(
      stream_motion::Status status = stream_motion::Status()) override;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STRICT_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_
