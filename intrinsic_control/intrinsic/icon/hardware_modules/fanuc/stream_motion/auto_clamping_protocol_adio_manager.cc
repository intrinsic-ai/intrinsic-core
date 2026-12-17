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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/auto_clamping_protocol_adio_manager.h"

#include <bit>
#include <bitset>
#include <cstring>
#include <memory>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/utils/byte_order.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc::stream_motion {

using ::intrinsic_fbs::AIOCommand;
using ::intrinsic_fbs::AIOStatus;
using ::intrinsic_fbs::DIOCommand;
using ::intrinsic_fbs::DIOStatus;

namespace {

// Check whether the mask is contiguous and starts at the least significant bit.
constexpr bool IsContiguousMask(const uint32_t mask) {
  return (mask != 0) && (std::popcount(mask) == std::countr_one(mask));
}

// Check whether the register type represents an analog register.
constexpr bool IsAnalog(
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType
        register_type) {
  using RegisterType = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  return register_type == RegisterType::ANALOG_INPUT ||
         register_type == RegisterType::ANALOG_OUTPUT;
}

// Get size of a single configuration block in bytes padded to 4 bytes.
constexpr size_t GetBlockSizeInBytes(
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig& config) {
  if (IsAnalog(config.register_type())) {
    // Channels are guaranteed to be contiguous.
    const auto num_channels{static_cast<size_t>(std::popcount(config.mask()))};
    const size_t raw_size{num_channels * sizeof(int16_t)};
    // Pad to a multiple of 4 bytes.
    return ((raw_size + kGpioPadding - 1) / kGpioPadding) * kGpioPadding;
  }
  // Since we currently only support masks with 16 contiguous bits, the block
  // size of any digital I/O will always be 4 bytes.
  return kGpioPadding;
}

// Map the register type to the internally used GPIO type since the strict and
// auto-clamping Stream Motion use different I/O types.
absl::StatusOr<GpioTypeAutoClampingProtocol> MapRegisterTypeToGpioType(
    const intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType
        register_type) {
  using RegisterType = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  switch (register_type) {
    case RegisterType::DIGITAL_INPUT:
      return GpioTypeAutoClampingProtocol::kDigitalInput;
    case RegisterType::DIGITAL_OUTPUT:
      return GpioTypeAutoClampingProtocol::kDigitalOutput;
    case RegisterType::ROBOT_INPUT:
      return GpioTypeAutoClampingProtocol::kRobotInput;
    case RegisterType::ROBOT_OUTPUT:
      return GpioTypeAutoClampingProtocol::kRobotOutput;
    case RegisterType::FLAG:
      return GpioTypeAutoClampingProtocol::kFlagRegister;
    case RegisterType::ANALOG_INPUT:
      return GpioTypeAutoClampingProtocol::kAnalogInput;
    case RegisterType::ANALOG_OUTPUT:
      return GpioTypeAutoClampingProtocol::kAnalogOutput;

    default:
      return absl::InvalidArgumentError(absl::StrCat(
          "Register type ",
          intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
              register_type),
          " cannot be mapped to supported GPIO types."));
  }
}

}  // namespace

absl::StatusOr<std::unique_ptr<AutoClampingProtocolAdioManager>>
AutoClampingProtocolAdioManager::Create(
    intrinsic::icon::HardwareInterfaceRegistry& interface_registry,
    const intrinsic_proto::icon::FanucConfig& fanuc_config) {
  if (fanuc_config.input_block_configs().size() +
          fanuc_config.output_block_configs().size() >
      kMaxGpioConfigs) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Too many configuration blocks: The total number of input and "
        "output blocks cannot exceed ",
        kMaxGpioConfigs, " but found ",
        fanuc_config.input_block_configs().size() +
            fanuc_config.output_block_configs().size(),
        " blocks."));
  }

  size_t requested_input_size{0};
  for (const auto& [name, config] : fanuc_config.input_block_configs()) {
    requested_input_size += GetBlockSizeInBytes(config);
  }
  if (requested_input_size > kMaxIoBufferLength) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Input block configurations too large. The total size cannot exceed ",
        kMaxIoBufferLength, " bytes. Found ", requested_input_size, " bytes."));
  }
  size_t requested_output_size{0};
  for (const auto& [name, config] : fanuc_config.output_block_configs()) {
    requested_output_size += GetBlockSizeInBytes(config);
  }
  if (requested_output_size > kMaxIoBufferLength) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Output block configurations too large. The total size cannot exceed ",
        kMaxIoBufferLength, " bytes. Found ", requested_output_size,
        " bytes."));
  }

  auto adio_manager = absl::WrapUnique(new AutoClampingProtocolAdioManager());
  for (const auto& [name, config] : fanuc_config.output_block_configs()) {
    INTR_RETURN_IF_ERROR(adio_manager->ValidateBlockConfig(name, config));

    const absl::string_view register_type_str =
        ::intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
            config.register_type());

    if (IsAnalog(config.register_type())) {
      std::vector<std::string> analog_signals;
      const size_t num_channels = std::popcount(config.mask());
      for (size_t i = 0; i < num_channels; ++i) {
        analog_signals.push_back(
            absl::StrCat(register_type_str, "[", config.index() + i, "]"));
      }
      INTR_ASSIGN_OR_RETURN(auto analog_output_command,
                            interface_registry.AdvertiseInterface<AIOCommand>(
                                name, analog_signals));
      adio_manager->output_command_blocks_.emplace_back(
          name, std::move(analog_output_command), config, absl::InfinitePast());
    } else {
      INTR_ASSIGN_OR_RETURN(const std::vector<std::string> write_signals,
                            MaskToSignalStrings(config.index(), config.mask(),
                                                register_type_str));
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

    if (IsAnalog(config.register_type())) {
      std::vector<std::string> analog_signals;
      const auto num_channels{
          static_cast<size_t>(std::popcount(config.mask()))};
      for (size_t i = 0; i < num_channels; ++i) {
        analog_signals.push_back(
            absl::StrCat(register_type_str, "[", config.index() + i, "]"));
      }
      INTR_ASSIGN_OR_RETURN(
          auto analog_input_status,
          interface_registry.AdvertiseMutableInterface<AIOStatus>(
              name, analog_signals));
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

absl::StatusOr<std::array<GpioConfiguration, kMaxGpioConfigs>>
AutoClampingProtocolAdioManager::GenerateGpioConfiguration() const {
  std::array<GpioConfiguration, kMaxGpioConfigs> gpio_config{};
  size_t index{0};

  for (const auto& block : output_command_blocks_) {
    const auto& config = block.config;
    INTR_ASSIGN_OR_RETURN(const auto gpio_type,
                          MapRegisterTypeToGpioType(config.register_type()));
    if (index < kMaxGpioConfigs) {
      gpio_config[index] = GpioConfiguration{
          .command_type = GpioCommandTypeAutoClampingProtocol::kIoCmd,
          .gpio_type = gpio_type,
          .start = config.index(),
          .length = static_cast<uint32_t>(std::popcount(config.mask())),
      };
    }
    ++index;
  }

  for (const auto& block : input_status_blocks_) {
    const auto& config = block.config;
    INTR_ASSIGN_OR_RETURN(const auto gpio_type,
                          MapRegisterTypeToGpioType(config.register_type()));
    if (index < kMaxGpioConfigs) {
      gpio_config[index] = GpioConfiguration{
          .command_type = GpioCommandTypeAutoClampingProtocol::kIoState,
          .gpio_type = gpio_type,
          .start = config.index(),
          .length = static_cast<uint32_t>(std::popcount(config.mask())),
      };
    }
    ++index;
  }

  if (index > kMaxGpioConfigs) {
    return absl::InternalError(absl::StrCat(
        "Too many block configurations to fit in GPIO configuration request. ",
        "Limit is ", kMaxGpioConfigs, "."));
  }

  return gpio_config;
}

intrinsic::icon::RealtimeStatus AutoClampingProtocolAdioManager::ReadInputs(
    const IoBuffer& io_status) {
  size_t offset{0};
  for (auto& block : input_status_blocks_) {
    const auto block_size = GetBlockSizeInBytes(block.config);
    if (offset + block_size > kMaxIoBufferLength) {
      return intrinsic::icon::InternalError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Input status buffer overflow. Failed to read block '",
              block.name, "' of size ", block_size, " bytes at offset ", offset,
              ". Total buffer size is ", kMaxIoBufferLength, " bytes."));
    }

    if (IsAnalog(block.config.register_type())) {
      if (!std::holds_alternative<
              intrinsic::icon::MutableHardwareInterfaceHandle<
                  intrinsic_fbs::AIOStatus>>(block.handle)) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Input block '", block.name,
                "' is analog but does not hold an AIOStatus handle. This is a "
                "bug."));
      }
      auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::AIOStatus>>(block.handle);
      const auto num_channels{
          static_cast<size_t>(std::popcount(block.config.mask()))};
      if (handle->mutable_signals()->size() != num_channels) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Analog input block '", block.name, "' does not have exactly ",
                num_channels, " signals."));
      }
      for (size_t i = 0; i < num_channels; ++i) {
        intrinsic::icon::LittleEndian<int16_t> le_int;
        std::memcpy(&le_int, &io_status[offset + i * sizeof(le_int)],
                    sizeof(le_int));
        const auto value = static_cast<double>(le_int.Load());
        handle->mutable_signals()->GetMutableObject(i)->mutate_value(value);
      }
    } else {
      if (!std::holds_alternative<
              intrinsic::icon::MutableHardwareInterfaceHandle<
                  intrinsic_fbs::DIOStatus>>(block.handle)) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Input block '", block.name,
                "' is digital but does not hold a DIOStatus handle. This is a "
                "bug."));
      }
      auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::DIOStatus>>(block.handle);
      intrinsic::icon::LittleEndian<uint32_t> le_raw_value;
      std::memcpy(&le_raw_value, &io_status[offset], sizeof(le_raw_value));
      const std::bitset<sizeof(le_raw_value) * 8> value{le_raw_value.Load()};
      for (size_t i = 0; i < handle->mutable_signals()->size(); ++i) {
        handle->mutable_signals()->GetMutableObject(i)->mutate_value(value[i]);
      }
    }
    offset += block_size;
  }
  return intrinsic::icon::OkStatus();
}

intrinsic::icon::RealtimeStatus AutoClampingProtocolAdioManager::SetOutputs(
    IoBuffer& io_command) {
  size_t offset{0};
  for (const auto& block : output_command_blocks_) {
    const auto block_size = GetBlockSizeInBytes(block.config);
    if (offset + block_size > kMaxIoBufferLength) {
      return intrinsic::icon::InternalError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Output command buffer overflow. Failed to write block '",
              block.name, "' of size ", block_size, " bytes at offset ", offset,
              ". Total buffer size is ", kMaxIoBufferLength, " bytes."));
    }

    if (IsAnalog(block.config.register_type())) {
      if (!std::holds_alternative<intrinsic::icon::HardwareInterfaceHandle<
              intrinsic_fbs::AIOCommand>>(block.handle)) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Output block '", block.name,
                "' is analog but does not hold an AIOCommand handle. This is a "
                "bug."));
      }
      auto& handle = std::get<
          intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::AIOCommand>>(
          block.handle);
      const auto num_channels{
          static_cast<size_t>(std::popcount(block.config.mask()))};
      if (handle->signals()->size() != num_channels) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Analog output block '", block.name, "' does not have exactly ",
                num_channels, " signals."));
      }
      std::memset(&io_command[offset], 0, block_size);
      for (size_t i = 0; i < num_channels; ++i) {
        const double value = handle->signals()->Get(i)->value();
        const intrinsic::icon::LittleEndian<int16_t> le_int{
            static_cast<int16_t>(value)};
        std::memcpy(&io_command[offset + i * sizeof(le_int)], &le_int,
                    sizeof(le_int));
      }
    } else {
      if (!std::holds_alternative<intrinsic::icon::HardwareInterfaceHandle<
              intrinsic_fbs::DIOCommand>>(block.handle)) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Output block '", block.name,
                "' is digital but does not hold a DIOCommand handle. This is a "
                "bug."));
      }
      auto& handle = std::get<
          intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::DIOCommand>>(
          block.handle);
      using Uint32LitteEndian = intrinsic::icon::LittleEndian<uint32_t>;
      std::bitset<sizeof(Uint32LitteEndian) * 8> value;
      for (size_t i = 0; i < handle->signals()->size(); ++i) {
        value[i] = handle->signals()->Get(i)->value();
      }
      const Uint32LitteEndian le_raw_value{
          static_cast<uint32_t>(value.to_ulong())};
      std::memcpy(&io_command[offset], &le_raw_value, sizeof(le_raw_value));
    }
    offset += block_size;
  }
  return intrinsic::icon::OkStatus();
}

bool AutoClampingProtocolAdioManager::IsRegisterTypeSupported(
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
    case IOBlockConfig::ANALOG_INPUT:
    case IOBlockConfig::ANALOG_OUTPUT:
      return true;
    default:
      return false;
  }
}

absl::Status AutoClampingProtocolAdioManager::ValidateBlockConfig(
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
        ", which is not supported in the auto-clamping Stream Motion "
        "protocol."));
  }

  if (config.index() == 0 || config.index() > 65535) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block index ", config.index(), " of block '", name,
                     "' must be between 1 and 65535."));
  }

  if (config.mask() == 0 || config.mask() > 0xFFFF) {
    return absl::InvalidArgumentError(
        absl::StrCat("Block mask ", config.mask(), " of block '", name,
                     "' is invalid. Must be between 1 and 65535."));
  }
  // Currently we only support contiguous masks.
  if (!IsContiguousMask(config.mask())) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Block mask ", config.mask(), " of block '", name,
        "' is not contiguous. Only contiguous masks are supported."));
  }

  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus
AutoClampingProtocolAdioManager::ReadDigitalAsAnalogInputs(
    IOBlockStatus& block, const std::bitset<kMaxSignalsPerBlock> values) {
  // Use real analog inputs instead.
  return intrinsic::icon::UnimplementedError(
      "Digital inputs reinterpreted as analog ones are not supported by this "
      "ADIO manager. Use analog inputs instead.");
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
