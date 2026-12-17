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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/strict_protocol_adio_manager.h"

#include <sys/types.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/log.h"
#include "absl/memory/memory.h"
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
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/utils/fixed_str_cat.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/logging/proto/context.pb.h"
#include "intrinsic/logging/proto/log_item.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc::stream_motion {

using ::intrinsic::icon::OkStatus;
using ::intrinsic::icon::RealtimeStatus;
using ::intrinsic::icon::RealtimeStatusOr;
using ::intrinsic_fbs::AIOCommand;
using ::intrinsic_fbs::AIOStatus;
using ::intrinsic_fbs::DIOCommand;
using ::intrinsic_fbs::DIOStatus;

namespace {

constexpr int kMaxDigitalIOBlockMask = 0xFFFF;
constexpr int kMaxDigitalIOBlockIndex = 0xFFFF;

// Check whether scaling factor has been set in Protobuf message. The purpose of
// this is to catch errors in case somebody sets this value manually to 0.0 and
// the value might be off by an epsilon.
template <typename T>
  requires std::floating_point<T>
bool IsScalingFactorSet(const T factor) {
  return std::abs(factor) > std::numeric_limits<T>::epsilon();
}

// Applies the scaling factor and offset from the `analog_conversion` to the
// `block_value`. This is the reverse operation of the output conversion.
constexpr double ApplyAnalogInputConversion(
    double block_value,
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig::AnalogConversion&
        analog_conversion) {
  if (IsScalingFactorSet(analog_conversion.scaling_factor())) {
    block_value *= analog_conversion.scaling_factor();
  }
  block_value += analog_conversion.offset();
  return block_value;
}

// Reverses the scaling factor and offset from the `analog_conversion` on the
// `block_value`. This is used for output conversion.
constexpr double ReverseAnalogOutputConversion(
    double block_value,
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig::AnalogConversion&
        analog_conversion) {
  block_value -= analog_conversion.offset();
  if (IsScalingFactorSet(analog_conversion.scaling_factor())) {
    block_value /= analog_conversion.scaling_factor();
  }
  return block_value;
}

// Creates a descriptive string for showing which signals are used like
// "DI[1-5,7-8,10,12-15]" based on which bitmask is used. Consecutive bits are
// shown as e.g. 1-5.
std::string MaskToFanucDIORange(const uint16_t starting_index,
                                const uint16_t mask,
                                const absl::string_view signal_prefix) {
  std::vector<std::string> parts;

  const std::bitset<kMaxSignalsPerBlock> bitset{mask};
  // Iterate through each bit in the bitset.
  for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
    // If the current bit is set, find the range of consecutive set bits.
    if (bitset.test(i)) {
      const size_t start_bit{i};
      size_t end_bit{i};
      // Expand the range to include all consecutive set bits.
      while (end_bit + 1 < kMaxSignalsPerBlock && bitset.test(end_bit + 1)) {
        ++end_bit;
      }
      // Add the range to the parts vector.
      if (start_bit == end_bit) {
        // Single bit set.
        parts.push_back(absl::StrCat(starting_index + start_bit));
      } else {
        // Consecutive bits set, format as a range.
        parts.push_back(absl::StrCat(starting_index + start_bit, "-",
                                     starting_index + end_bit));
      }
      // Skip to the end of the found range in the next iteration.
      i = end_bit;
    }
  }

  return absl::StrCat(signal_prefix, "[", absl::StrJoin(parts, ","), "]");
}

}  // namespace

absl::StatusOr<std::unique_ptr<StrictProtocolAdioManager>>
StrictProtocolAdioManager::Create(
    intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
    const intrinsic_proto::icon::FanucConfig& fanuc_config,
    const AdioCycleConfig& cycle_config) {
  auto adio_manager =
      absl::WrapUnique(new StrictProtocolAdioManager(cycle_config));
  for (auto& [name, config] : fanuc_config.output_block_configs()) {
    INTR_RETURN_IF_ERROR(adio_manager->ValidateBlockConfig(name, config));

    const absl::string_view register_type_str =
        ::intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
            config.register_type());
    INTR_ASSIGN_OR_RETURN(
        const std::vector<std::string> write_signals,
        MaskToSignalStrings(config.index(), config.mask(), register_type_str));

    if (config.has_analog_conversion()) {
      // For analog outputs, we advertise a single signal representing
      // the entire block.
      const std::string analog_output_description =
          MaskToFanucDIORange(config.index(), config.mask(), register_type_str);
      INTR_ASSIGN_OR_RETURN(
          auto analog_output_command,
          interface_registry.AdvertiseInterface<AIOCommand>(
              name, std::vector<std::string>{analog_output_description}));
      adio_manager->output_command_blocks_.emplace_back(
          name, std::move(analog_output_command), config, absl::InfinitePast());
    } else {
      INTR_ASSIGN_OR_RETURN(auto digital_output_command,
                            interface_registry.AdvertiseInterface<DIOCommand>(
                                name, write_signals));
      adio_manager->output_command_blocks_.emplace_back(
          name, std::move(digital_output_command), config,
          absl::InfinitePast());
    }
  }

  for (auto& [name, config] : fanuc_config.input_block_configs()) {
    INTR_RETURN_IF_ERROR(adio_manager->ValidateBlockConfig(name, config));

    const absl::string_view register_type_str =
        ::intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
            config.register_type());
    if (config.has_analog_conversion()) {
      // Read consecutive digital inputs as analog input.
      const std::string analog_input_description{MaskToFanucDIORange(
          config.index(), config.mask(), register_type_str)};
      INTR_ASSIGN_OR_RETURN(
          auto analog_input_status,
          interface_registry.AdvertiseMutableInterface<AIOStatus>(
              name, std::vector<std::string>{analog_input_description}));
      adio_manager->input_status_blocks_.emplace_back(
          name, std::move(analog_input_status), config, absl::InfinitePast());
    } else {
      INTR_ASSIGN_OR_RETURN(const std::vector<std::string> input_signals,
                            MaskToSignalStrings(config.index(), config.mask(),
                                                register_type_str));
      INTR_ASSIGN_OR_RETURN(
          auto digital_input_status,
          interface_registry.AdvertiseMutableInterface<DIOStatus>(
              name, input_signals));
      adio_manager->input_status_blocks_.emplace_back(
          name, std::move(digital_input_status), config, absl::InfinitePast());
    }
  }
  return adio_manager;
}

intrinsic::icon::RealtimeStatus StrictProtocolAdioManager::SetOutputs(
    StrictCommandDoublePrecisionPacket& command_packet) {
  if (output_command_blocks_.empty()) {
    command_packet.write_io_type = GpioTypeStrictProtocol::kNone;
    return OkStatus();
  }
  if (current_output_block_index_ >= output_command_blocks_.size()) {
    return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
        "Current output block index ", current_output_block_index_,
        " is out of range. Max index is ", output_command_blocks_.size() - 1,
        "."));
  }
  auto& block = output_command_blocks_[current_output_block_index_];
  std::bitset<kMaxSignalsPerBlock> register_data;
  const auto mask = std::bitset<kMaxSignalsPerBlock>(block.config.mask());
  if (block.config.has_analog_conversion()) {
    // Analog outputs.
    if (!std::holds_alternative<intrinsic::icon::HardwareInterfaceHandle<
            intrinsic_fbs::AIOCommand>>(block.handle)) {
      return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
          "Output block '", block.name,
          "' has analog interpretation but is not an analog output."));
    }
    auto& handle = std::get<
        intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::AIOCommand>>(
        block.handle);
    if (handle->signals()->size() != 1) {
      return intrinsic::icon::InternalError(
          RealtimeStatus::StrCat("Analog output block size is not 1, but ",
                                 handle->signals()->size()));
    }
    // Apply scaling factor and offset. Reverse operation than for the inputs.
    const double block_value = ReverseAnalogOutputConversion(
        handle->signals()->Get(0)->value(), block.config.analog_conversion());
    // Value needs to be clamped to uint16_t range otherwise the process will
    // die with SIGILL.
    const auto block_int_value = static_cast<uint16_t>(
        std::clamp(block_value, 0.0,
                   static_cast<double>(std::numeric_limits<uint16_t>::max())));
    const std::bitset<kMaxSignalsPerBlock> block_bitset{block_int_value};
    // The used outputs on FANUC side might not be consecutive, but
    // in Flowstate they should be. io_index is used to keep track of the
    // current output index on Flowstate side.
    size_t io_index{0};
    for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
      if (!mask.test(i)) {
        continue;
      }
      register_data.set(i, block_bitset.test(io_index));
      ++io_index;
    }
  } else {
    // Digital outputs.
    if (!std::holds_alternative<intrinsic::icon::HardwareInterfaceHandle<
            intrinsic_fbs::DIOCommand>>(block.handle)) {
      return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
          "Output block '", block.name,
          "' has digital interpretation but is not a digital output."));
    }
    auto& handle = std::get<
        intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::DIOCommand>>(
        block.handle);
    // The used outputs on FANUC side might not be consecutive, but in Flowstate
    // they are. io_index is used to keep track of the current output index on
    // Flowstate side.
    size_t io_index{0};
    for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
      // Check if the output at bit i is to be used.
      if (!mask.test(i)) {
        continue;
      }
      register_data.set(i, handle->signals()->Get(io_index)->value());
      ++io_index;
    }
  }
  command_packet.write_io_type =
      static_cast<GpioTypeStrictProtocol>(block.config.register_type());
  command_packet.write_io_index = block.config.index();
  command_packet.write_io_mask = block.config.mask();
  command_packet.write_io_value =
      static_cast<uint16_t>(register_data.to_ulong());
  block.last_update_time = absl::Now();

  // Prepare index for next cycle.
  current_output_block_index_ =
      (current_output_block_index_ + 1) % output_command_blocks_.size();

  // Check if any output block is too old.
  const absl::Duration kMaxOutputBlockAge =
      cycle_config_.cycle_duration *
      (output_command_blocks_.size() + cycle_config_.buffer_size + 1);
  for (auto& block : output_command_blocks_) {
    const auto age = absl::Now() - block.last_update_time;
    if (age > kMaxOutputBlockAge) {
      return intrinsic::icon::DeadlineExceededError(RealtimeStatus::StrCat(
          "Output block '", block.name, "' has not been updated for ",
          absl::ToDoubleMilliseconds(age), " ms. Max allowed age is ",
          absl::ToDoubleMilliseconds(kMaxOutputBlockAge), " ms."));
    }
  }

  return OkStatus();
}

intrinsic::icon::RealtimeStatus StrictProtocolAdioManager::RequestInputs(
    StrictCommandDoublePrecisionPacket& command_packet) {
  if (input_status_blocks_.empty()) {
    command_packet.read_io_type = GpioTypeStrictProtocol::kNone;
    return OkStatus();
  }

  if (current_input_block_index_ >= input_status_blocks_.size()) {
    return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
        "Current input block index ", current_input_block_index_,
        " is out of range. Max index is ", input_status_blocks_.size() - 1,
        "."));
  }
  const auto& block = input_status_blocks_[current_input_block_index_];
  const auto& config = block.config;
  INTRINSIC_RT_LOG_FIRST(INFO)
      << "Requesting first input block: " << config.index()
      << " mask: " << config.mask() << " type: " << config.register_type();

  command_packet.read_io_type =
      static_cast<GpioTypeStrictProtocol>(block.config.register_type());
  command_packet.read_io_idx = config.index();
  command_packet.read_io_mask = config.mask();

  // Prepare index for next cycle.
  current_input_block_index_ =
      (current_input_block_index_ + 1) % input_status_blocks_.size();

  return OkStatus();
}

intrinsic::icon::RealtimeStatus StrictProtocolAdioManager::ReadInputs(
    const StrictStatusPacket& status_packet, const bool check_for_stale_data) {
  if (input_status_blocks_.empty()) {
    return OkStatus();
  }

  const uint16_t index{status_packet.read_io_idx.Load()};
  const uint16_t mask{status_packet.read_io_mask.Load()};

  if (index > 0) {
    INTRINSIC_RT_LOG_FIRST(INFO)
        << "Got first IO block: index: " << index << " mask: " << mask;
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        auto current_input_block,
        FindMatchingInputBlock(
            static_cast<::intrinsic_proto::icon::FanucConfig::IOBlockConfig::
                            RegisterType>(status_packet.read_io_type),
            index, mask));
    auto& block = *current_input_block;

    if (block.config.has_analog_conversion()) {
      INTRINSIC_RT_RETURN_IF_ERROR(ReadDigitalAsAnalogInputs(
          block, std::bitset<kMaxSignalsPerBlock>(
                     status_packet.read_io_value.Load())));
    } else {
      INTRINSIC_RT_RETURN_IF_ERROR(
          ReadDigitalInputs(block, std::bitset<kMaxSignalsPerBlock>(
                                       status_packet.read_io_value.Load())));
    }

    block.last_update_time = absl::Now();
  }
  if (check_for_stale_data) {
    // Check if any input block is too old.
    const absl::Duration kMaxInputBlockAge =
        cycle_config_.cycle_duration *
        (input_status_blocks_.size() + cycle_config_.buffer_size + 1);
    for (auto& status : input_status_blocks_) {
      const auto age = absl::Now() - status.last_update_time;
      if (age > kMaxInputBlockAge) {
        return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
            "Input block '", status.name, "' has not been updated for ",
            absl::ToDoubleMilliseconds(age), " ms. Max allowed age is ",
            absl::ToDoubleMilliseconds(kMaxInputBlockAge), " ms."));
      }
    }
  }
  return OkStatus();
}

intrinsic::icon::RealtimeStatus
StrictProtocolAdioManager::ReadDigitalAsAnalogInputs(
    IOBlockStatus& block, const std::bitset<kMaxSignalsPerBlock> values) {
  if (!std::holds_alternative<intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::AIOStatus>>(block.handle)) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Input block '", block.name,
            "' has analog interpretation but is not an analog input."));
  }
  auto& analog_conversion = block.config.analog_conversion();
  auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::AIOStatus>>(block.handle);

  // The used inputs from FANUC might not be consecutive, but we want to
  // interpret them as consecutive inputs based on the mask.
  std::bitset<kMaxSignalsPerBlock> block_bitset{0};
  // Index of the signal in the ICON block.
  size_t io_index{0};
  // Protobuf only offers 32-bit integers. The FANUC mask is only 16 bits.
  // Therefore, we convert the proto mask here and cut off all the additional
  // bits. This is also documented in the proto file.
  const auto mask = std::bitset<kMaxSignalsPerBlock>(block.config.mask());
  for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
    if (!mask.test(i)) {
      continue;
    }
    block_bitset.set(io_index, values.test(i));
    ++io_index;
  }
  // Apply scaling factor and offset. Reverse operation than for the outputs.
  const double block_value = ApplyAnalogInputConversion(
      static_cast<double>(block_bitset.to_ulong()), analog_conversion);
  if (handle->mutable_signals()->size() != 1) {
    return intrinsic::icon::InternalError(
        RealtimeStatus::StrCat("Analog input block size is not 1, but ",
                               handle->mutable_signals()->size()));
  }
  handle->mutable_signals()->GetMutableObject(0)->mutate_value(block_value);
  return OkStatus();
}

bool StrictProtocolAdioManager::IsRegisterTypeSupported(
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType
        register_type) {
  using IOBlockConfig = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  if (register_type == IOBlockConfig::INVALID ||
      !IOBlockConfig::RegisterType_IsValid(register_type)) {
    return false;
  }
  switch (register_type) {
    case IOBlockConfig::DIGITAL_INPUT:
    case IOBlockConfig::DIGITAL_OUTPUT:
    case IOBlockConfig::ROBOT_INPUT:
    case IOBlockConfig::ROBOT_OUTPUT:
    case IOBlockConfig::FLAG:
    case IOBlockConfig::STANDARD_OPERATOR_PANEL_INPUT:
    case IOBlockConfig::STANDARD_OPERATOR_PANEL_OUTPUT:
    case IOBlockConfig::WELD_INPUT:
    case IOBlockConfig::WELD_OUTPUT:
    case IOBlockConfig::USER_OPERATOR_PANEL_INPUT:
    case IOBlockConfig::USER_OPERATOR_PANEL_OUTPUT:
    case IOBlockConfig::WIRE_SOLDERING_INPUT:
    case IOBlockConfig::WIRE_SOLDERING_OUTPUT:
    case IOBlockConfig::MARKER:
      return true;
    default:
      return false;
  }
}

absl::Status StrictProtocolAdioManager::ValidateBlockConfig(
    const absl::string_view name,
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig& config) const {
  if (name.empty()) {
    return absl::InvalidArgumentError("Block name cannot be empty.");
  }
  if (config.register_type() ==
          intrinsic_proto::icon::FanucConfig::IOBlockConfig::INVALID ||
      !intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType_IsValid(
          config.register_type())) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block '", name,
                     "' has invalid register type: ", config.register_type()));
  }
  if (!IsRegisterTypeSupported(config.register_type())) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Block '", name, "' has register type: ",
        intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
            config.register_type()),
        ", which is not supported in the strict Stream Motion protocol."));
  }
  if (config.mask() > kMaxDigitalIOBlockMask) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block mask ", config.mask(), " of block '", name,
                     "' is too large for a ", kMaxSignalsPerBlock,
                     "-bit mask. Max value is ", kMaxDigitalIOBlockMask, "."));
  }
  if (config.mask() == 0) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block mask of block '", name,
                     "' is zero - please set a non-zero mask to use at "
                     "least one signal."));
  }
  if (config.index() > kMaxDigitalIOBlockIndex) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Block index ", config.index(), " of block '", name,
        "' is too large for a ", kMaxDigitalIOBlockIndex,
        "-bit index. Max value is ", kMaxDigitalIOBlockIndex, "."));
  }
  auto& address_range_mapping = GetAddressRangeMapping();
  const auto it = address_range_mapping.find(config.register_type());
  if (it == address_range_mapping.end()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Register type ", config.register_type(), " is not supported."));
  }
  if (config.index() >
      ToFanucIndex(OpcuaIndex(it->second.end_index - it->second.start_index))
          .value()) {
    return absl::OutOfRangeError(
        absl::StrCat("Block index ", config.index(), " of block '", name,
                     "' is outside the supported range ([]",
                     it->second.start_index, ", ", it->second.end_index,
                     "]) for register type ", config.register_type(), "."));
  }

  if (config.index() == 0) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block index ", config.index(), " of block '", name,
                     "' cannot be zero."));
  }

  return absl::OkStatus();
}

}  // namespace fanuc::stream_motion

namespace intrinsic::icon::hardware_interface_traits {
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOStatus,
                                 intrinsic_fbs::BuildDIOStatus,
                                 "intrinsic_fbs.DigitalInputStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::AIOStatus,
                                 intrinsic_fbs::BuildAIOStatus,
                                 "intrinsic_fbs.AnalogInputStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOCommand,
                                 intrinsic_fbs::BuildDIOCommand,
                                 "intrinsic_fbs.DigitalOutputCommand")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::AIOCommand,
                                 intrinsic_fbs::BuildAIOCommand,
                                 "intrinsic_fbs.AnalogOutputCommand")
}  // namespace intrinsic::icon::hardware_interface_traits
