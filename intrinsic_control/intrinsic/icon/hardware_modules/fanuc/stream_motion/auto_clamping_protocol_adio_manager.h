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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_ADIO_MANAGER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_ADIO_MANAGER_H_

#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_base.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"

namespace fanuc::stream_motion {

// The ADIO manager for the auto-clamping Stream Motion protocol. This Stream
// Motion protocol version also supports analog I/Os. The I/O configuration
// has to be communicated to the controller before requesting the controller to
// stream status packets to the IPC.
class AutoClampingProtocolAdioManager : public AdioManagerBase {
 public:
  // Factory function to create an AutoClampingProtocolAdioManager. The
  // interface registry is used to register the digital input and output
  // interfaces. The fanuc_config is used to read IO blocks are configured.
  static absl::StatusOr<std::unique_ptr<AutoClampingProtocolAdioManager>>
  Create(intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
         const intrinsic_proto::icon::FanucConfig& fanuc_config);

  // Generate the GPIO configuration to be sent to the FANUC controller.
  // This configuration has to be sent to the controller ahead of time and can't
  // be changed while the Stream Motion communication is active.
  absl::StatusOr<std::array<GpioConfiguration, kMaxGpioConfigs>>
  GenerateGpioConfiguration() const INTRINSIC_NON_REALTIME_ONLY;

  // Reads the inputs from the status packet's buffer and updates the digital
  // and analog input status in the shared memory segment.
  // As there are different packet types that all hold the same single io_status
  // field, we are passing that one to the ADIO manager instead of the packet
  // itself.
  intrinsic::icon::RealtimeStatus ReadInputs(const IoBuffer& io_status)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Sets the outputs in the command packet's buffer from the shared memory
  // output command interfaces.
  // As there are different packet types that all hold the same single io_status
  // field, we are passing that one to the ADIO manager instead of the packet
  // itself.
  intrinsic::icon::RealtimeStatus SetOutputs(IoBuffer& io_command)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Check whether register type is supported by the Stream Motion protocol
  // version.
  static bool IsRegisterTypeSupported(
      intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType
          register_type) INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  AutoClampingProtocolAdioManager() = default;

  absl::Status ValidateBlockConfig(
      absl::string_view name,
      const intrinsic_proto::icon::FanucConfig::IOBlockConfig& config)
      const override INTRINSIC_NON_REALTIME_ONLY;

  // This is not supported by the auto-clamping Stream Motion protocol. Please
  // use analog inputs instead.
  intrinsic::icon::RealtimeStatus ReadDigitalAsAnalogInputs(
      IOBlockStatus& block, std::bitset<kMaxSignalsPerBlock> values) override
      INTRINSIC_CHECK_REALTIME_SAFE;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_AUTO_CLAMPING_PROTOCOL_ADIO_MANAGER_H_
