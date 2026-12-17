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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STRICT_PROTOCOL_ADIO_MANAGER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STRICT_PROTOCOL_ADIO_MANAGER_H_

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/icon/control/parts/hal/adio_part/hal_adio_part_config.pb.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_base.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"

namespace fanuc::stream_motion {

// The ADIO manager for the strict Stream Motion protocol reads one input block
// and writes one output block per cycle. The requested blocks are not fixed but
// can change even after the status output stream was initiated. `ReadInputs()`
// checks if any input block is outdated and returns an error if so.
// `SetOutputs()` checks if any output block is outdated and returns an error if
// so. Expected usage: When motion is enabled, the Stream Motion client calls
// `ReadInputs(StatusPacket)` to provide the new data via the status packet.
// When motion is disabled, a non-rt thread calls `UpdateInputsNonRealtime()`,
// which reads the inputs via OPC UA and stores them in a realtime safe buffer.
// Then a realtime thread reads them using `ReadInputsFromOpcuaBuffer()`.
class StrictProtocolAdioManager : public AdioManagerBase {
 public:
  // Signals per block in the strict Stream Motion implementation.
  static constexpr size_t kMaxSignalsPerBlock{16};

  // Factory function to create an `StrictProtocolAdioManager`. The interface
  // registry is used to register the digital input and output interfaces. The
  // `fanuc_config` is used to read the configured I/O blocks. The
  // `cycle_config` is used to determine how long it takes cycle through all the
  // I/O blocks and when an input did not receive an update in time.
  static absl::StatusOr<std::unique_ptr<StrictProtocolAdioManager>> Create(
      intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
      const intrinsic_proto::icon::FanucConfig& fanuc_config,
      const AdioCycleConfig& cycle_config);

  // Sets the outputs in the command packet from the shared memory digital
  // output command interface. Checks if any output block is outdated and
  // returns an error if so.
  intrinsic::icon::RealtimeStatus SetOutputs(
      StrictCommandDoublePrecisionPacket& command_packet)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Requests the inputs via the command packet. FANUC will provide the inputs
  // in one of the next status packets. It's not in the next status packet since
  // we have a command buffer and we cycle through the inputs in multiple
  // cycles.
  intrinsic::icon::RealtimeStatus RequestInputs(
      StrictCommandDoublePrecisionPacket& command_packet)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Reads the inputs from the status packet and updates the digital input
  // status in the shared memory segment. Checks if any input block is outdated
  // and returns an error if so.
  // If `check_for_stale_data` is true, returns `DeadlineExceededError` if any
  // input block is outdated. Returns `InternalError` on mismatches of the input
  // block configuration.
  intrinsic::icon::RealtimeStatus ReadInputs(
      const StrictStatusPacket& status_packet,
      bool check_for_stale_data) INTRINSIC_CHECK_REALTIME_SAFE;

  // Check whether register type is supported by the Stream Motion protocol
  // version.
  static bool IsRegisterTypeSupported(
      intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType
          register_type) INTRINSIC_CHECK_REALTIME_SAFE;

  StrictProtocolAdioManager(const AdioCycleConfig& cycle_config)
      : cycle_config_{cycle_config} {}

  StrictProtocolAdioManager() = delete;

  absl::Status ValidateBlockConfig(
      absl::string_view name,
      const intrinsic_proto::icon::FanucConfig::IOBlockConfig& config)
      const override INTRINSIC_NON_REALTIME_ONLY;

  intrinsic::icon::RealtimeStatus ReadDigitalAsAnalogInputs(
      IOBlockStatus& block, std::bitset<kMaxSignalsPerBlock> values) override
      INTRINSIC_CHECK_REALTIME_SAFE;

  // The configuration for cycling over I/O blocks.
  AdioCycleConfig cycle_config_;

  // The index of the current output block to write to. Used to cycle through
  // the blocks. One block is written during each control cycle.
  size_t current_output_block_index_ = 0;
  // The index of the current input block to read from. Used to cycle through
  // the blocks. One block is read during each control cycle.
  size_t current_input_block_index_ = 0;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STRICT_PROTOCOL_ADIO_MANAGER_H_
