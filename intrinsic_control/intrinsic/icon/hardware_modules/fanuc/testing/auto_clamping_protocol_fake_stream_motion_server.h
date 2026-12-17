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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_AUTO_CLAMPING_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_AUTO_CLAMPING_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_

#include <array>
#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"

namespace fanuc {

// A fake server that mimics the auto-clamping Fanuc Stream Motion protocol for
// testing. It replies to incoming UDP packets based on their type. Supports
// only joint position commands, not Cartesian commands.
class AutoClampingProtocolFakeStreamMotionServer
    : public FakeStreamMotionServer {
 public:
  // Creates a new fake Stream Motion server for the auto-clamping protocol.
  static absl::StatusOr<
      std::unique_ptr<AutoClampingProtocolFakeStreamMotionServer>>
  Create(const Config& config);

  // Stops the server thread and closes the socket before tearing down the
  // derived class.
  ~AutoClampingProtocolFakeStreamMotionServer() override;

  // Returns the joint positions in Fanuc convention (degrees, independent
  // joints, since auto-clamping Stream Motion decouples joints 2 and 3).
  std::array<double, stream_motion::kMaxAxisNumber> GetFanucJointPositions()
      const override;

  absl::Status HandleControllerConfigurationGet(
      const stream_motion::ControllerConfigurationGetPacket& request) override;

  absl::Status HandleAutoClampedStatusOutputStart(
      const stream_motion::AutoClampedStatusOutputStartPacket& request)
      override;

  absl::Status HandleAutoClampedCommand(
      const stream_motion::AutoClampedCommandPacket& command_packet) override;

  absl::Status HandleGpioConfigurationSet(
      const stream_motion::GpioConfigurationSetRequestPacket& request) override;

 private:
  explicit AutoClampingProtocolFakeStreamMotionServer(const Config& config);

  // Create a status packet with the given `status`.
  // Uses `AutoClampedStatusWithForcePacket` without force/torque values by
  // default, since this is what is expected on more recent FANUC controller
  // firmwares.
  stream_motion::AutoClampedStatusWithForcePacket CreateStatusResponsePacket(
      stream_motion::Status status = stream_motion::Status());

  absl::Status SendStatusResponse(
      stream_motion::Status status = stream_motion::Status()) override;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_AUTO_CLAMPING_PROTOCOL_FAKE_STREAM_MOTION_SERVER_H_
