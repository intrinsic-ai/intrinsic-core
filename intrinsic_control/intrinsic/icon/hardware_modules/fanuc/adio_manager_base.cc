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

#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_base.h"

#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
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

absl::Status AdioManagerBase::UpdateInputsNonRealtime(
    FanucOpcuaClient& opcua_client) {
  std::vector<std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                        std::vector<bool>>>
      new_digital_inputs;
  std::vector<std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                        std::vector<uint16_t>>>
      new_analog_inputs;

  const auto& address_range_mapping = GetAddressRangeMapping();
  // Iterate over all configured input blocks and read the corresponding inputs
  // from the OPC UA server.
  for (auto& status : input_status_blocks_) {
    const ::intrinsic_proto::icon::FanucConfig::IOBlockConfig& config =
        status.config;
    const auto register_type =
        ::intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType(
            config.register_type());
    const auto register_type_str =
        ::intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType_Name(
            config.register_type());
    const auto it = address_range_mapping.find(register_type);
    if (it == address_range_mapping.end()) {
      return absl::InvalidArgumentError(
          absl::StrCat("Register type ", register_type, " is not supported."));
    }
    const auto& [io_source_type, start, end] = it->second;
    // The maximum zero-based OPC UA index accessed is:
    //   zero_based_start_index + kMaxSignalsPerBlock - 1
    // Since zero_based_start_index is config.index() - 1, this simplifies to:
    //   config.index() + kMaxSignalsPerBlock - 2
    if (config.index() + kMaxSignalsPerBlock - 2 > end - start) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Register type ", register_type_str, " has only ", end - start + 1,
          " signals available, but block '", status.name, "' ends at index ",
          config.index() + kMaxSignalsPerBlock - 1));
    }
    // Read the signals from the OPC-UA server.
    switch (io_source_type) {
      case OpcuaIoSourceType::kDiscreteInputs: {
        INTR_ASSIGN_OR_RETURN(
            PartialDiscreteIos partial_ios,
            opcua_client.ReadPartialDiscreteIos(
                OpcuaIndex(start) + ToOpcuaIndex(FanucIndex(config.index())),
                kMaxSignalsPerBlock));
        new_digital_inputs.push_back(
            std::make_pair(config, std::move(partial_ios.values)));
        break;
      }
      case OpcuaIoSourceType::kCoils: {
        INTR_ASSIGN_OR_RETURN(
            PartialDiscreteIos partial_ios,
            opcua_client.ReadPartialCoils(
                OpcuaIndex(start) + ToOpcuaIndex(FanucIndex(config.index())),
                kMaxSignalsPerBlock));
        new_digital_inputs.push_back(
            std::make_pair(config, std::move(partial_ios.values)));
        break;
      }
      case OpcuaIoSourceType::kInputRegisters: {
        INTR_ASSIGN_OR_RETURN(
            PartialAnalogIos partial_ios,
            opcua_client.ReadPartialInputRegisters(
                OpcuaIndex(start) + ToOpcuaIndex(FanucIndex(config.index())),
                std::popcount(config.mask())));
        new_analog_inputs.push_back(
            std::make_pair(config, std::move(partial_ios.values)));
        break;
      }
      default: {
        return absl::InternalError(absl::StrCat(
            "Unknown I/O source type: ",
            static_cast<std::underlying_type_t<decltype(io_source_type)>>(
                io_source_type)));
      }
    }
  }
  // Push the new input states to the buffer to make them available for the
  // realtime thread.
  const absl::Time update_timestamp{absl::Now()};
  if (!new_digital_inputs.empty()) {
    // We are using a single timestamp for all input blocks. This should be fine
    // since the OPCUA server is non-realtime anyway and we don't know how old
    // the data is exactly. The timestamp exists only to prevent very outdated
    // data to be written to the buffer.
    *digital_input_buffer_.GetFreeBuffer() = {std::move(new_digital_inputs),
                                              update_timestamp};
    digital_input_buffer_.CommitFreeBuffer();
  }
  if (!new_analog_inputs.empty()) {
    *analog_input_buffer_.GetFreeBuffer() = {std::move(new_analog_inputs),
                                             update_timestamp};
    analog_input_buffer_.CommitFreeBuffer();
  }
  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus AdioManagerBase::ReadInputsFromOpcuaBuffer() {
  if (input_status_blocks_.empty()) {
    return intrinsic::icon::OkStatus();
  }
  DigitalInputBufferElement* new_digital_inputs;
  if (digital_input_buffer_.GetActiveBuffer(&new_digital_inputs)) {
    if (absl::Now() - new_digital_inputs->update_time >
        kMaxNonRealtimeInputBufferAge) {
      return intrinsic::icon::DeadlineExceededError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Non-realtime digital input buffer is stale. Age: ",
              absl::ToDoubleSeconds(absl::Now() -
                                    new_digital_inputs->update_time),
              " s. Max accepted age is ",
              absl::ToDoubleSeconds(kMaxNonRealtimeInputBufferAge), " s."));
    }
    const std::vector<
        std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                  std::vector<bool>>>& digital_inputs =
        new_digital_inputs->data;
    for (auto& block : digital_inputs) {
      auto matching_block = FindMatchingInputBlock(
          // Register type of the block represented by an enum.
          block.first.register_type(),
          // Starting index of the block.
          block.first.index(),
          // Mask used for the block.
          block.first.mask());
      if (!matching_block.ok()) {
        return intrinsic::icon::InternalError(absl::StrCat(
            "No matching input block from OPC UA found for type ",
            static_cast<int>(block.first.register_type()), " index ",
            block.first.index(), " mask ", block.first.mask()));
      }
      const std::bitset<kMaxSignalsPerBlock> values{
          BoolVectorToBitset(block.second)};
      if (!matching_block.value()->config.has_analog_conversion()) {
        if (!std::holds_alternative<
                intrinsic::icon::MutableHardwareInterfaceHandle<
                    intrinsic_fbs::DIOStatus>>(
                matching_block.value()->handle)) {
          return intrinsic::icon::InternalError(
              intrinsic::icon::RealtimeStatus::StrCat(
                  "Input block '", matching_block.value()->name,
                  "' has digital interpretation but is not a digital input."));
        }
        INTRINSIC_RT_RETURN_IF_ERROR(
            ReadDigitalInputs(*matching_block.value(), values));
      } else {
        // Read consecutive digital inputs as analog input.
        if (!std::holds_alternative<
                intrinsic::icon::MutableHardwareInterfaceHandle<
                    intrinsic_fbs::AIOStatus>>(
                matching_block.value()->handle)) {
          return intrinsic::icon::InternalError(
              intrinsic::icon::RealtimeStatus::StrCat(
                  "Input block '", matching_block.value()->name,
                  "' has analog interpretation but is not an analog input."));
        }
        auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
            intrinsic_fbs::AIOStatus>>(matching_block.value()->handle);
        if (handle->mutable_signals()->size() != 1) {
          return intrinsic::icon::InternalError(
              "Analog input block size is not 1.");
        }
        INTRINSIC_RT_RETURN_IF_ERROR(
            ReadDigitalAsAnalogInputs(*matching_block.value(), values));
      }
    }
  }

  AnalogInputBufferElement* new_analog_inputs;
  if (analog_input_buffer_.GetActiveBuffer(&new_analog_inputs)) {
    if (absl::Now() - new_analog_inputs->update_time >
        kMaxNonRealtimeInputBufferAge) {
      return intrinsic::icon::DeadlineExceededError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Non-realtime analog input buffer is stale. Age: ",
              absl::ToDoubleSeconds(absl::Now() -
                                    new_analog_inputs->update_time),
              " s. Max accepted age is ",
              absl::ToDoubleSeconds(kMaxNonRealtimeInputBufferAge), " s."));
    }
    const std::vector<
        std::pair<::intrinsic_proto::icon::FanucConfig::IOBlockConfig,
                  std::vector<uint16_t>>>& analog_inputs{
        new_analog_inputs->data};
    for (auto& block : analog_inputs) {
      auto matching_block = FindMatchingInputBlock(
          block.first.register_type(), block.first.index(), block.first.mask());
      if (!matching_block.ok()) {
        return intrinsic::icon::InternalError(absl::StrCat(
            "No matching input block from OPC UA found for type ",
            static_cast<int>(block.first.register_type()), " index ",
            block.first.index(), " mask ", block.first.mask()));
      }
      if (!std::holds_alternative<
              intrinsic::icon::MutableHardwareInterfaceHandle<
                  intrinsic_fbs::AIOStatus>>(matching_block.value()->handle)) {
        return intrinsic::icon::InternalError(
            intrinsic::icon::RealtimeStatus::StrCat(
                "Input block '", matching_block.value()->name,
                "' is configured as analog register but is not an analog "
                "input."));
      }
      auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::AIOStatus>>(matching_block.value()->handle);
      const auto num_channels{
          static_cast<size_t>(std::popcount(block.first.mask()))};
      if (handle->mutable_signals()->size() != num_channels) {
        return intrinsic::icon::InternalError(
            absl::StrCat("Analog input block size is not ", num_channels, "."));
      }
      if (block.second.size() != num_channels) {
        return intrinsic::icon::InternalError(
            absl::StrCat("Analog input buffer size ", block.second.size(),
                         " does not match mask size ", num_channels, "."));
      }
      for (size_t i = 0; i < num_channels; ++i) {
        handle->mutable_signals()->GetMutableObject(i)->mutate_value(
            static_cast<double>(block.second[i]));
      }
    }
  }

  return intrinsic::icon::OkStatus();
}

void AdioManagerBase::UpdateAllBlockTimestamps(absl::Time timestamp) {
  for (auto& status : input_status_blocks_) {
    status.last_update_time = timestamp;
  }
  for (auto& command : output_command_blocks_) {
    command.last_update_time = timestamp;
  }
}

void AdioManagerBase::ClearOpcuaBuffer() {
  DigitalInputBufferElement* digital_ptr{nullptr};
  digital_input_buffer_.GetActiveBuffer(&digital_ptr);
  AnalogInputBufferElement* analog_ptr{nullptr};
  analog_input_buffer_.GetActiveBuffer(&analog_ptr);
}

absl::StatusOr<std::vector<std::string>> AdioManagerBase::MaskToSignalStrings(
    uint16_t starting_index, uint16_t mask,
    const absl::string_view register_type) {
  const std::bitset<kMaxSignalsPerBlock> bitset{static_cast<uint16_t>(mask)};
  std::vector<std::string> signals;
  signals.reserve(bitset.size());
  for (auto i = 0; i < bitset.size(); ++i) {
    if (!bitset[i]) {
      continue;
    }
    signals.push_back(
        absl::StrCat(register_type, "[", starting_index + i, "]"));
  }
  return signals;
}

std::bitset<kMaxSignalsPerBlock> AdioManagerBase::BoolVectorToBitset(
    const std::vector<bool>& bool_vector) {
  std::bitset<kMaxSignalsPerBlock> bitset{};
  for (size_t i = 0; i < bitset.size(); ++i) {
    bitset[i] = bool_vector[i];
  }
  return bitset;
}

intrinsic::icon::RealtimeStatus AdioManagerBase::ReadDigitalInputs(
    AdioManagerBase::IOBlockStatus& block,
    const std::bitset<kMaxSignalsPerBlock> values) {
  size_t io_index{0};
  const std::bitset<kMaxSignalsPerBlock> mask{block.config.mask()};
  // The used inputs from FANUC might not be consecutive, but we want to
  // report them as consecutive inputs. Therefore, we skip all bits that are not
  // set in the mask.
  for (size_t i = 0; i < mask.size(); ++i) {
    // Check if the input at bit i is to be used.
    if (!mask.test(i)) {
      continue;
    }
    if (!std::holds_alternative<intrinsic::icon::MutableHardwareInterfaceHandle<
            intrinsic_fbs::DIOStatus>>(block.handle)) {
      return intrinsic::icon::InternalError(
          intrinsic::icon::RealtimeStatus::StrCat(
              "Input block '", block.name,
              "' has digital interpretation but is not a digital input."));
    }
    auto& handle = std::get<intrinsic::icon::MutableHardwareInterfaceHandle<
        intrinsic_fbs::DIOStatus>>(block.handle);
    handle->mutable_signals()->GetMutableObject(io_index)->mutate_value(
        values.test(i));
    ++io_index;
  }
  return intrinsic::icon::OkStatus();
}

intrinsic::icon::RealtimeStatusOr<AdioManagerBase::IOBlockStatus*>
AdioManagerBase::FindMatchingInputBlock(
    ::intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType io_type,
    const uint16_t block_index, const uint16_t block_mask) {
  for (size_t i = 0; i < input_status_blocks_.size(); ++i) {
    auto& block = input_status_blocks_[i];
    auto& config = input_status_blocks_[i].config;
    if (block_index == config.index() && block_mask == config.mask() &&
        io_type == block.config.register_type()) {
      return &block;
    }
  }
  return intrinsic::icon::InternalError(intrinsic::icon::RealtimeStatus::StrCat(
      "No matching input block found for index ", block_index, ", mask 0x",
      absl::Hex(block_mask, absl::kZeroPad4), ", type ",
      static_cast<std::underlying_type_t<decltype(io_type)>>(io_type), "."));
}

}  // namespace fanuc
