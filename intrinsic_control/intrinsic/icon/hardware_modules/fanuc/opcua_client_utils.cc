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

#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "intrinsic/util/status/status_macros.h"
#include "re2/re2.h"

namespace fanuc {

// FANUC R30iA uses kgcm^2 for inertia (Hint: Seemingly, only on this interface.
// The teach pendant uses kgfcms^2 or kgms^2).
constexpr double kKgm2ToKgcms2 = 100 * 100;

uint16_t StringSizeTo16BitWordCount(size_t size) {
  return std::ceil(static_cast<double>(size) / 2);
}

OpcuaIndex ToOpcuaIndex(FanucIndex fanux_index) {
  CHECK_GT(fanux_index.value(), 0);
  return OpcuaIndex(fanux_index.value() - 1);
}

FanucIndex ToFanucIndex(OpcuaIndex opcua_index) {
  CHECK_LT(opcua_index.value(), std::numeric_limits<uint16_t>::max());
  return FanucIndex(opcua_index.value() + 1);
}

absl::StatusOr<FanucVersion> StringToFanucControlBoxVersion(
    absl::string_view version_string) {
  // Our understanding of the FANUC version, e.g. 7DF5/55, is the following:
  // - All versions start with 7D so far
  // - F is the the major version (e.g. in the other FANUC version
  //   representation F is version 9, H is version 10)
  // - 5 is the minor version, e.g. 7DF5 corresponds to 9.40
  // - The number after the slash is the patch version. Each major/minor version
  //   is maintained in parallel until it is completely discontinued.
  static const LazyRE2 kVersionRegex = {"7D([HF])\\d+/(\\d+)"};
  absl::string_view type;
  absl::string_view patch_str;
  if (RE2::PartialMatch(version_string, *kVersionRegex, &type, &patch_str)) {
    int patch;
    if (!absl::SimpleAtoi(patch_str, &patch)) {
      return absl::InvalidArgumentError(
          absl::StrCat("Invalid patch version: ", patch_str));
    }

    if (type == "F") {
      return FanucVersion{std::string(version_string),
                          FanucControlBoxVersion::kR30iBPlus, patch};
    }
    if (type == "H") {
      return FanucVersion{std::string(version_string),
                          FanucControlBoxVersion::kR50iA, patch};
    }
  }
  return absl::InvalidArgumentError(absl::StrCat(
      "Invalid FANUC control box version string: ", version_string));
}

absl::StatusOr<SystemVariableMappings>
SystemVariableMappings::CreateForR30iBPlus(
    FanucIndex address_start, FanucIndex payload_index,
    absl::string_view user_input_signals_var_name) {
  SystemVariableMappings mappings;
  INTR_ASSIGN_OR_RETURN(
      auto next_address,
      mappings.AddMapping(SystemVariableMapping{address_start, 2,
                                                "$PARAM_GROUP[1].$MAX_PAYLOAD",
                                                kFloatMappingMultiplier},
                          kMaxPayloadMappingName));
  INTR_ASSIGN_OR_RETURN(next_address,
                        mappings.AddConsecutivePayloadMappingsForR30iBPlus(
                            next_address, payload_index));
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{next_address, 1, "$SCR.$ITP_TIME", 1.0},
          kCycleDurationMappingName));
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{next_address, 18,
                                std::string(user_input_signals_var_name), 1.0},
          kUserInputSignalsMappingName));
  // The single step mapping is used to check if the robot is in single step
  // mode. It is not used to set the single step mode.
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{next_address, 1, "$SSR.$singlestep", 1.0},
          kSingleStepMappingName));
  INTR_ASSIGN_OR_RETURN(
      next_address, mappings.AddMapping(
                        SystemVariableMapping{next_address, 2,
                                              std::string("$FAST_CLOCK"), 1.0},
                        kFastClockSystemMappingName));

  return mappings;
}

absl::StatusOr<SystemVariableMappings> SystemVariableMappings::CreateForR50iA(
    FanucIndex address_start, FanucIndex payload_index,
    absl::string_view user_input_signals_var_name) {
  SystemVariableMappings mappings;
  INTR_ASSIGN_OR_RETURN(
      auto next_address,
      mappings.AddMapping(
          SystemVariableMapping{address_start, 2, {}, kFloatMappingMultiplier},
          kMaxPayloadMappingName));
  INTR_ASSIGN_OR_RETURN(next_address,
                        mappings.AddConsecutivePayloadMappingsForR50iA(
                            next_address, payload_index));
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(SystemVariableMapping{next_address, 1, {}, 1.0},
                          kCycleDurationMappingName));
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{next_address, 18,
                                std::string(user_input_signals_var_name), 1.0},
          kUserInputSignalsMappingName));
  // The single step mapping is used to check if the robot is in single step
  // mode. It is not used to set the single step mode.
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{next_address, 1,
                                "$PROGRAM_EXECUTION.IN_SINGLE_STEP_MODE", 1.0},
          kSingleStepMappingName));
  INTR_ASSIGN_OR_RETURN(
      next_address,
      mappings.AddMapping(
          SystemVariableMapping{
              next_address, 2, std::string("$PROGRAM_EXECUTION.SYSTEM_COUNTER"),
              1.0},
          kFastClockSystemMappingName));

  return mappings;
}

absl::StatusOr<FanucIndex> SystemVariableMappings::AddMapping(
    const SystemVariableMapping& mapping,
    std::optional<absl::string_view> mapping_name) {
  if (mapping_name.has_value() && mapping_name->empty()) {
    return absl::InvalidArgumentError("Mapping name must not be empty.");
  }
  if (mapping.var_name.has_value() && mapping.var_name->empty()) {
    return absl::InvalidArgumentError(
        "Mapping variable name must not be empty.");
  }
  constexpr FanucIndex kMaxAddress(16384);
  if (mapping.address > kMaxAddress) {
    return absl::InvalidArgumentError(
        absl::StrCat("Mapping address must be <= ", kMaxAddress.value(), "."));
  }
  if (mapping.address == FanucIndex(0)) {
    return absl::InvalidArgumentError("Mapping address must be > 0.");
  }
  if (mapping.size > kMaxAddress.value()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Mapping size must be <= ", kMaxAddress.value(), "."));
  }
  if (mapping.size == 0) {
    return absl::InvalidArgumentError("Mapping size must be > 0.");
  }
  if (mapping.address.value() + mapping.size > kMaxAddress.value() + 1) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Mapping address + size must be <= ", kMaxAddress.value() + 1, "."));
  }
  if (!mapping.var_name.has_value() && !mapping_name.has_value()) {
    return absl::InvalidArgumentError(
        "var_name and mapping_name must not be unset at the same time.");
  }
  const std::string mapping_name_to_use =
      mapping_name.has_value() ? std::string(*mapping_name) : *mapping.var_name;
  if (mappings_.contains(mapping_name_to_use)) {
    return absl::AlreadyExistsError(absl::StrCat(
        "Mapping '", mapping_name_to_use, "' already exists at address ",
        mappings_[mapping_name_to_use].address.value()));
  }
  mappings_[mapping_name_to_use] = mapping;
  return mapping.address + FanucIndex(mapping.size);
}

absl::StatusOr<FanucIndex>
SystemVariableMappings::AddConsecutivePayloadMappingsForR30iBPlus(
    FanucIndex address_start, FanucIndex payload_index) {
  constexpr absl::string_view kPayloadSysVarName = "$PLST_GRP1";
  const auto prefix =
      absl::StrCat(kPayloadSysVarName, "[", payload_index.value(), "].");
  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(SystemVariableMapping{address_start, 2,
                                       absl::StrCat(prefix, "$PAYLOAD"),
                                       kFloatMappingMultiplier},
                 std::string(kPayloadMassMappingName)));
  constexpr std::array<absl::string_view, 6> kPayloadCogNames = {
      "$PAYLOAD_X",  "$PAYLOAD_Y",  "$PAYLOAD_Z",
      "$PAYLOAD_IX", "$PAYLOAD_IY", "$PAYLOAD_IZ"};
  for (const auto& cog_name : kPayloadCogNames) {
    INTR_ASSIGN_OR_RETURN(address_start,
                          AddMapping(SystemVariableMapping{
                              address_start, 2, absl::StrCat(prefix, cog_name),
                              kFloatMappingMultiplier}));
  }
  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(SystemVariableMapping{
          address_start, StringSizeTo16BitWordCount(kPayloadComment.size()),
          absl::StrCat(prefix + "$COMMENT"), 1.0}));

  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(SystemVariableMapping{address_start, 1, "$PLST_PARNUM[1]", 1},
                 std::string(kCurrentPayloadIndexMappingName)));
  return address_start;
}

absl::StatusOr<FanucIndex>
SystemVariableMappings::AddConsecutivePayloadMappingsForR50iA(
    FanucIndex address_start, FanucIndex payload_index) {
  constexpr absl::string_view kPayloadSysVarName = "$PAYLOAD_DATA";
  const auto prefix = absl::StrCat(kPayloadSysVarName, ".");
  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(SystemVariableMapping{address_start, 2,
                                       absl::StrCat(prefix, "MASS[1,",
                                                    payload_index.value(), "]"),
                                       kFloatMappingMultiplier},
                 std::string(kPayloadMassMappingName)));
  constexpr std::array<absl::string_view, 6> kPayloadCogNames = {
      "CENTER_OF_GRAVITY_X", "CENTER_OF_GRAVITY_Y", "CENTER_OF_GRAVITY_Z",
      "INERTIA_X",           "INERTIA_Y",           "INERTIA_Z"};
  for (const auto& cog_name : kPayloadCogNames) {
    INTR_ASSIGN_OR_RETURN(
        address_start,
        AddMapping(SystemVariableMapping{
            address_start, 2,
            absl::StrCat(prefix, cog_name, "[1,", payload_index.value(), "]"),
            kFloatMappingMultiplier}));
  }
  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(SystemVariableMapping{
          address_start, StringSizeTo16BitWordCount(kPayloadComment.size()),
          absl::StrCat(prefix, "COMMENT", "[1,", payload_index.value(), "]"),
          1.0}));

  INTR_ASSIGN_OR_RETURN(
      address_start,
      AddMapping(
          SystemVariableMapping{address_start, 1,
                                "$PAYLOAD_DATA.ACTIVE_SCHEDULE_NUMBER[1]", 1},
          std::string(kCurrentPayloadIndexMappingName)));
  return address_start;
}

absl::StatusOr<SystemVariableMapping> SystemVariableMappings::GetMapping(
    absl::string_view mapping_name) const {
  if (!mappings_.contains(mapping_name)) {
    return absl::NotFoundError(absl::StrCat(
        "Mapping '", mapping_name, "' not found. Available: ",
        absl::StrJoin(mappings_, ", ", [&](std::string* out, auto pair) {
          out->append(pair.first);
        })));
  }
  return mappings_.at(mapping_name);
}

std::pair<FanucIndex, FanucIndex>
SystemVariableMappings::ComputeUsedHoldingRegisterRange() const {
  FanucIndex min_address(std::numeric_limits<FanucIndex::ValueType>::max());
  FanucIndex max_address(1);
  for (const auto& [name, mapping] : mappings_) {
    min_address = std::min(min_address, mapping.address);
    max_address = FanucIndex(std::max<FanucIndex::ValueType>(
        max_address.value(), mapping.address.value() + mapping.size - 1));
  }
  return std::make_pair(min_address, max_address);
}

absl::StatusOr<absl::Duration> UptimeResolution(
    FanucControlBoxVersion version) {
  switch (version) {
    case FanucControlBoxVersion::kR30iBPlus:
      return absl::Milliseconds(2);
    case FanucControlBoxVersion::kR50iA:
      return absl::Milliseconds(1);
    case FanucControlBoxVersion::kUnknown:
    default:
      return absl::UnknownError(
          "FANUC control box version is not set or unknown.");
  }
}

absl::StatusOr<double> InertiaConversionFactor(FanucControlBoxVersion version) {
  switch (version) {
    case FanucControlBoxVersion::kR30iBPlus:
      return kKgm2ToKgcms2;
    case FanucControlBoxVersion::kR50iA:
      return 1.0;
    case FanucControlBoxVersion::kUnknown:
    default:
      return absl::UnknownError(
          "FANUC control box version is not set or unknown.");
  }
}

}  // namespace fanuc
