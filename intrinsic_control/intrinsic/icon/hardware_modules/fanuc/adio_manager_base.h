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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_BASE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_BASE_H_

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_interface_traits.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc {

// Currently we are using a maximum block size of 16 for both Stream Motion
// protocols even though the auto-clamping Stream Motion protocol could handle
// much more than that. For consistency and legacy reasons we restrict this for
// now. In order to support both we would have to change the way that the I/Os
// are configured by the user.
static constexpr size_t kMaxSignalsPerBlock = 16;

// Base class for the FANUC ADIO manager holding the implementation for reading
// I/Os over OPC UA. The packet-specific parsing functions are only implemented
// in the derived classes for each individual protocol.
class AdioManagerBase : public AdioManagerInterface {
 public:
  // The maximum age of the non-realtime input buffer after which the data is
  // considered stale.
  static constexpr absl::Duration kMaxNonRealtimeInputBufferAge =
      absl::Seconds(2);

  absl::Status UpdateInputsNonRealtime(FanucOpcuaClient& opcua_client) override
      INTRINSIC_NON_REALTIME_ONLY;

  intrinsic::icon::RealtimeStatus ReadInputsFromOpcuaBuffer() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  void UpdateAllBlockTimestamps(absl::Time timestamp = absl::Now()) override
      INTRINSIC_CHECK_REALTIME_SAFE;

  void ClearOpcuaBuffer() override INTRINSIC_CHECK_REALTIME_SAFE;

 protected:
  template <typename T>
  struct IOBlock {
    // The name of the block.
    const std::string name;
    // Shared memory handle to the block.
    T handle;
    // The configuration of the block as received from the user.
    ::intrinsic_proto::icon::FanucConfig_IOBlockConfig config;
    // The last time the block was updated.
    absl::Time last_update_time = absl::InfinitePast();
  };

  using IOBlockCommand = IOBlock<std::variant<
      intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::DIOCommand>,
      intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::AIOCommand>>>;
  using IOBlockStatus = IOBlock<std::variant<
      intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::DIOStatus>,
      intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::AIOStatus>>>;

  AdioManagerBase() = default;
  // Disallow copy, assign and move to avoid slicing and in order to have clear
  // ownership of the shared memory handles.
  AdioManagerBase(const AdioManagerBase&) = delete;
  AdioManagerBase& operator=(const AdioManagerBase&) = delete;
  AdioManagerBase(AdioManagerBase&& other) = delete;
  AdioManagerBase& operator=(AdioManagerBase&& other) = delete;

  // Validate the configuration of a single I/O block. This is used to check
  // whether the block configuration conforms to the restrictions imposed by the
  // particular Stream Motion protocol version.
  virtual absl::Status ValidateBlockConfig(
      absl::string_view name,
      const intrinsic_proto::icon::FanucConfig::IOBlockConfig& config) const
      INTRINSIC_NON_REALTIME_ONLY = 0;

  // Converts a mask to a vector of signal strings representing the signal
  // enumeration as found on the FANUC controller. The index of a signal is
  // therefore `starting_index`+bit_index, e.g. "digital_input[4]" for
  // index 2 and mask 0b0100.
  static absl::StatusOr<std::vector<std::string>> MaskToSignalStrings(
      uint16_t starting_index, uint16_t mask,
      absl::string_view register_type) INTRINSIC_NON_REALTIME_ONLY;

  // Converts a vector of bool to a bitset with a fixed size. If the vector is
  // larger than the bitset, the excessive values will be ignored.
  static std::bitset<kMaxSignalsPerBlock> BoolVectorToBitset(
      const std::vector<bool>& bool_vector) INTRINSIC_CHECK_REALTIME_SAFE;

  // Finds the I/O block configuration matching the given register type, index,
  // and mask. Returns a pointer to the matching block status, or an error if
  // not found.
  intrinsic::icon::RealtimeStatusOr<IOBlockStatus*> FindMatchingInputBlock(
      ::intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType io_type,
      uint16_t block_index, uint16_t block_mask) INTRINSIC_CHECK_REALTIME_SAFE;

  // Decodes digital signal values from the register bitset and updates the
  // digital signals in shared memory according to the block configuration.
  intrinsic::icon::RealtimeStatus ReadDigitalInputs(
      IOBlockStatus& block,
      std::bitset<kMaxSignalsPerBlock> values) INTRINSIC_CHECK_REALTIME_SAFE;

  // Decodes consecutive digital register bits from the register bitset,
  // converts them to a single analog value using the configured scale and
  // offset, and updates the analog signal in shared memory.
  // This is only supported by the strict Stream Motion implementation, the
  // auto-clamping one will return an error.
  virtual intrinsic::icon::RealtimeStatus ReadDigitalAsAnalogInputs(
      IOBlockStatus& block, std::bitset<kMaxSignalsPerBlock> values)
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Blocks of digital and analog output commands.
  std::vector<IOBlockCommand> output_command_blocks_;
  // Blocks of digital and analog input status.
  std::vector<IOBlockStatus> input_status_blocks_;

  struct DigitalInputBufferElement {
    // A vector of bools for each configured input block.
    std::vector<std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                          std::vector<bool>>>
        data;
    // The time when the data was updated. This is used to check if the data is
    // too old. This it the time when it was received from the OPC-UA client.
    absl::Time update_time = absl::InfinitePast();
  };
  // Buffer for digital input status. The buffer is updated in
  // `UpdateInputsNonRealtime()` and read from in `ReadInputsFromOpcuaBuffer()`.
  intrinsic::AsyncBuffer<DigitalInputBufferElement> digital_input_buffer_;

  struct AnalogInputBufferElement {
    // A vector of analog values for each configured input block.
    std::vector<std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                          std::vector<uint16_t>>>
        data;
    // The time when the data was updated. This is used to check if the data is
    // too old. This it the time when it was received from the OPC-UA client.
    absl::Time update_time = absl::InfinitePast();
  };
  // Buffer for analog input status. The buffer is updated in
  // `UpdateInputsNonRealtime()` and read from in `ReadInputsFromOpcuaBuffer()`.
  intrinsic::AsyncBuffer<AnalogInputBufferElement> analog_input_buffer_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_BASE_H_
