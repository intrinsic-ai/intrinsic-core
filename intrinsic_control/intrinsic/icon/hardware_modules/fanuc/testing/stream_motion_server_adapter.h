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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STREAM_MOTION_SERVER_ADAPTER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STREAM_MOTION_SERVER_ADAPTER_H_

#include <cstdint>
#include <optional>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/udp_server_client.h"

namespace fanuc::stream_motion {

// The adapter is the base class for mock and fake servers.
class StreamMotionServerAdapter {
 public:
  StreamMotionServerAdapter(absl::string_view local_host, uint16_t local_port,
                            absl::Duration timeout);

  virtual ~StreamMotionServerAdapter() = default;

  virtual absl::Status Connect() { return server_.Connect(); }

  // Receive and handle a single request. If the request is not received within
  // the specifiec timeout, an error is returned. If no timeout is provided, the
  // default timeout is used.
  virtual absl::Status HandleRequest(
      std::optional<absl::Duration> timeout = std::nullopt);

  // Handle an individual packet by dispatching it to the corresponding handler
  // function.
  virtual absl::Status HandlePacket(absl::Span<const uint8_t> request,
                                    int64_t received_size);

  // Handlers for the individual packet types. Default to unimplemented.
  virtual absl::Status HandleStrictStatusOutputStart(
      const StrictStatusOutputStartPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleStrictCommandSinglePrecision(
      const StrictCommandSinglePrecisionPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleStatusOutputStop(
      const StatusOutputStopPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleLimitsGet(const LimitsGetRequestPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleCurrentCommandPosition(
      const CurrentCommandPositionRequestPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleStrictCommandDoublePrecision(
      const StrictCommandDoublePrecisionPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleVersionNumberGet(
      const VersionNumberGetPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleControllerConfigurationGet(
      const ControllerConfigurationGetPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleControllerConfigurationSet(
      const ControllerConfigurationSetPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleAutoClampedStatusOutputStart(
      const AutoClampedStatusOutputStartPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleAutoClampedCommand(
      const AutoClampedCommandPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleGpioConfigurationSet(
      const GpioConfigurationSetRequestPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

  virtual absl::Status HandleForceSensorConfigurationSet(
      const ForceSensorConfigurationSetPacket& packet) {
    return absl::UnimplementedError("Not implemented");
  }

 protected:
  intrinsic::icon::UdpServer server_;
  absl::Duration timeout_;
  std::vector<uint8_t> buffer_;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_STREAM_MOTION_SERVER_ADAPTER_H_
