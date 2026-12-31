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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_STREAM_MOTION_CLIENT_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_STREAM_MOTION_CLIENT_H_

#include <optional>

#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/auto_clamping_protocol_adio_manager.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"

namespace fanuc::stream_motion {

// This is the auto-clamping Stream Motion protocol implementation, in FANUC's
// documentation sometimes also referred to as jerk-limited as it clamps the
// inputs in case they exceed the limits.
class AutoClampingProtocolStreamMotionClient
    : public StreamMotionClientInterface {
 public:
  using StreamMotionClientInterface::StreamMotionClientInterface;

  // Creates a UDP socket client to communicate with FANUC's stream motion
  // server and connects to it.
  // `controller_ip` describes the IP to which the client shall connect to.
  // `timeout` specifies how long we shall wait for incoming packets before
  // timing out.
  static absl::StatusOr<std::unique_ptr<AutoClampingProtocolStreamMotionClient>>
  Create(const std::string& controller_ip, uint16_t port,
         const absl::Duration& timeout) INTRINSIC_NON_REALTIME_ONLY;

  absl::StatusOr<AdioManagerInterface*> CreateAdioManager(
      intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
      const intrinsic_proto::icon::FanucConfig& fanuc_config,
      const AdioCycleConfig& cycle_config) override INTRINSIC_NON_REALTIME_ONLY;

  // For the auto-clamping Stream Motion protocol, the I/Os have to be mapped
  // before initializing the streaming of the status packet. This function has
  // therefore to be called before calling `StartCommunication` may be called.
  absl::Status InitializeIos() override INTRINSIC_NON_REALTIME_ONLY;

  // Sends ForceSensorConfigurationSetPacket (packet 205) to select or reset the
  // controller force/torque sensor while Stream Motion is active.
  intrinsic::icon::RealtimeStatus ConfigureForceSensor(
      ForceSensorType sensor_type,
      ForceSensorReset reset = ForceSensorReset::kDoNothing) override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus StartCommunication() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus StopCommunication() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus WriteCommand(
      const GeneralizedCommand& command) override INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatusOr<GeneralizedStatus> ReadStatus(
      bool read_ios, bool check_for_stale_data,
      std::optional<absl::Time>& receive_time) override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatusOr<CurrentCommandPosition>
  ReadCurrentCommandPosition(const absl::Duration timeout = absl::Seconds(0.5))
      override INTRINSIC_CHECK_REALTIME_SAFE;

 protected:
  intrinsic::icon::RealtimeStatusOr<GeneralizedStatus> ParseStatus(
      const AutoClampedStatusPacket& status_packet,
      const std::optional<absl::Time>& receive_time)
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatusOr<GeneralizedStatus> ParseStatus(
      const AutoClampedStatusWithForcePacket& status_packet,
      const std::optional<absl::Time>& receive_time)
      INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  std::unique_ptr<AutoClampingProtocolAdioManager> auto_clamping_adio_manager_;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_STREAM_MOTION_CLIENT_H_
