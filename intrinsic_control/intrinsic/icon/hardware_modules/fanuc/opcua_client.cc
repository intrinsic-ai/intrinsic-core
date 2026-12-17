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

#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"

#include <array>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/functional/function_ref.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/hardware/opcua/opcua_client.h"
#include "intrinsic/hardware/opcua/opcua_raii_types.h"
#include "intrinsic/hardware/opcua/opcua_read_request.h"
#include "intrinsic/hardware/opcua/opcua_read_response.h"
#include "intrinsic/hardware/opcua/opcua_write_request.h"
#include "intrinsic/hardware/opcua/opcua_write_response.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/math/inertia_utils.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "intrinsic/world/robot_payload/robot_payload_base.h"
#include "open62541/common.h"
#include "open62541/types.h"

namespace fanuc {

namespace {

// Number of system variables needed for the payload. 1 for mass, 3 for cog and
// 3 for inertia.
constexpr size_t kPayloadVariables = 7;
// Size of the payload variables, which are 32bit floats, in 16 bit words.
constexpr size_t kPayloadVariableSize = kPayloadVariables * 2;

// Offset of UO (UserOutput) in Discrete Inputs array. Defined in the FANUC
// OPCUA manual (B-83284EN-2/09).
const OpcuaIndex kUoOffset(21000);

// The default values the outputs should be in before modifying them for the
// different tasks. Note: FANUC indices start from 1 while C++ indices start
// from 0.
const std::vector<int16_t>& DefaultOutputs() {
  static auto* outputs = new std::vector<int16_t>{
      1,  // IMSTP
      1,  // HOLD
      1,  // SFSPD
      0,  // Cycle Stop (reacts on rising edge to true)
      0,  // Fault Reset (reacts on rising edge to true)
      0,  // Start (reacts on rising edge to true)
      0,  // Home
      1,  // Enable
      // PNS1..8
      0, 0, 0, 0, 0, 0, 0, 0,
      0,  // PNS Strobe
      0   // Prod Start (reacts on rising edge to true)
  };
  return *outputs;
}

// The program on the FANUC is encoded in the style of PNS<0001 ... 9999>.
// By default, we select PNS0003 on our controller. `pns_strobe` is the
// probe bit, which need to be toggled to select the program. `prod_start`
// starts the program.
intrinsic::opcua::WriteRequest SelectProgramRequest(int program,
                                                    OpcuaIndex index_offset,
                                                    bool pns_strobe,
                                                    bool prod_start) {
  intrinsic::opcua::WriteRequest req(kHoldingRegistersNodeId);
  std::vector<int16_t> array_values = DefaultOutputs();

  std::bitset<8> binary_encoding = program;
  for (int i = 0; i < 8; ++i) {
    array_values[8 + i] = binary_encoding[i];
  }
  array_values[16] = pns_strobe;
  array_values[17] = prod_start;
  req.SetArrayValue(0, array_values, index_offset.value());

  return req;
}

// Cycle stop request is on index 3. This aborts the program if on the FANUC
// teach pendant in Menu > System > Config the setting `CSTOPI for ABORT` and
// `Abort all Programs by CSTOPI` are set to true. (You could also just set the
//  $SHELL_CFG.$USE_ABORT and $SHELL_CFG.$CSTOPI_ALL system variables.)
static intrinsic::opcua::WriteRequest ToggleCycleStopRequest(
    OpcuaIndex index_offset) {
  intrinsic::opcua::WriteRequest req(kHoldingRegistersNodeId);
  std::vector<int16_t> array_values = DefaultOutputs();

  array_values[3] = true;  // "Cycle Stop"

  req.SetArrayValue(0, array_values, index_offset.value());

  return req;
}

static intrinsic::opcua::WriteRequest ToggleClearFaultsRequest(
    OpcuaIndex index_offset) {
  intrinsic::opcua::WriteRequest req(kHoldingRegistersNodeId);
  std::vector<int16_t> array_values = DefaultOutputs();

  array_values[4] = true;  // clear_faults (toogle)
  req.SetArrayValue(0, array_values, index_offset.value());

  return req;
}

static intrinsic::opcua::WriteRequest ToggleOffRequest(
    OpcuaIndex index_offset) {
  intrinsic::opcua::WriteRequest req(kHoldingRegistersNodeId);
  std::vector<int16_t> array_values = DefaultOutputs();
  req.SetArrayValue(0, array_values, index_offset.value());
  return req;
}

static intrinsic::opcua::ReadRequest AlarmStateRequest() {
  intrinsic::opcua::ReadRequest req(kAlarmNodeId);
  return req;
}

// Formats the OPC UA index range string for array slicing.
// If size is 1, returns a single index (e.g. "2002").
// If size > 1, returns a range of indices (e.g. "0:15").
static std::string FormatIndexRange(OpcuaIndex offset, size_t size) {
  if (size == 1) {
    return absl::StrCat(offset.value());
  }
  return absl::StrCat(offset.value(), ":", offset.value() + size - 1);
}

}  // namespace

absl::StatusOr<FanucOpcuaClient> FanucOpcuaClient::Create(
    const std::string& controller_ip, absl::Duration opcua_command_delay,
    FanucIndex payload_index,
    const SystemVariableMappings& system_variable_mappings,
    FanucControlBoxVersion control_box_version, uint16_t port) {
  if (controller_ip.empty()) {
    return absl::InvalidArgumentError("No ip set for Fanuc controller.");
  }
  intrinsic::opcua::OpcuaClient opcua_client(
      absl::StrCat("opc.tcp://", controller_ip, ":", port, kFanucUaServerPath),
      intrinsic::opcua::OpcuaClient::Authentication(), kOpcuaResponseTimeout,
      absl::ZeroDuration());
  INTR_RETURN_IF_ERROR(opcua_client.Connect());
  INTR_RETURN_IF_ERROR(opcua_client.KeepConnectionHealthyOrReconnect());
  INTR_ASSIGN_OR_RETURN(auto ui_mapping, system_variable_mappings.GetMapping(
                                             kUserInputSignalsMappingName));
  const auto holding_register_ui_offset = ToOpcuaIndex(ui_mapping.address);
  FanucOpcuaClient client(std::move(opcua_client), opcua_command_delay,
                          payload_index, holding_register_ui_offset,
                          system_variable_mappings, control_box_version);

  absl::MutexLock lock(client.client_lock_);
  INTR_RETURN_IF_ERROR(client.SetupSystemVariableMapping());
  return client;
}

FanucOpcuaClient::FanucOpcuaClient(
    intrinsic::opcua::OpcuaClient opcua_client,
    absl::Duration opcua_command_delay, FanucIndex payload_index,
    OpcuaIndex index_offset,
    const SystemVariableMappings& system_variable_mappings,
    FanucControlBoxVersion control_box_version) noexcept
    : client_lock_(),
      opcua_client_(std::move(opcua_client)),
      holding_register_ui_offset_(index_offset),
      opcua_command_delay_(opcua_command_delay),
      system_variable_mappings_(system_variable_mappings),
      payload_index_(payload_index),
      control_box_version_(control_box_version) {
  opcua_client_.SetStateCallback(
      [this](UA_Client* client, UA_SecureChannelState channelState,
             UA_SessionState sessionState, UA_StatusCode connectStatus) {
        if (!UA_StatusCode_isGood(connectStatus)) {
          this->bad_connection_since_system_variable_mapping_ = true;
        }
      });
}

FanucOpcuaClient::FanucOpcuaClient(FanucOpcuaClient&& other) noexcept
    : client_lock_(),
      opcua_client_(std::move(other.opcua_client_)),
      holding_register_ui_offset_(other.holding_register_ui_offset_),
      opcua_command_delay_(std::move(other.opcua_command_delay_)),
      system_variable_mappings_(std::move(other.system_variable_mappings_)),
      payload_index_(other.payload_index_),
      control_box_version_(other.control_box_version_) {
  opcua_client_.SetStateCallback(
      [this](UA_Client* client, UA_SecureChannelState channelState,
             UA_SessionState sessionState, UA_StatusCode connectStatus) {
        if (!UA_StatusCode_isGood(connectStatus)) {
          this->bad_connection_since_system_variable_mapping_ = true;
        }
      });
}

absl::Status FanucOpcuaClient::SelectProgram(int program_number) {
  if (program_number <= 0) {
    return absl::InvalidArgumentError("Program number cannot be <= 0.");
  }
  LOG(INFO) << "Selecting program " << program_number;
  // We need to:
  // 1. Turn off the PNS strobe and select the program.
  // 2. Still set the program selection and turn on the PNS strobe.
  // The first write reconnects if needed: this is usually the first OPC-UA
  // request after a long motion phase (e.g. in `ClearFaults()`), in which the
  // connection might have gone stale. Repeating it after a reconnect is safe,
  // since it only sets absolute values with the PNS strobe off.
  INTR_ASSIGN_OR_RETURN(
      auto write_response,
      Write(SelectProgramRequest(program_number, holding_register_ui_offset_,
                                 /*pns_strobe=*/false, /*prod_start=*/false),
            /*reconnect=*/true));
  absl::SleepFor(opcua_command_delay_);
  INTR_ASSIGN_OR_RETURN(
      write_response,
      Write(SelectProgramRequest(program_number, holding_register_ui_offset_,
                                 /*pns_strobe=*/true, /*prod_start=*/false)));
  // A timeout that is so high that FANUC should always be done with selecting
  // the program in case we missed the SNACK pulse signal, but so low that its
  // not annoying if we have a cell that sets the UIs itself (then we don't get
  // the SNACK pulse).
  const auto kSelectProgramTimeout = absl::Seconds(1);
  const auto deadline = absl::Now() + kSelectProgramTimeout;
  bool got_snack = false;  // SNACK = Signal Number Acknowledgement
  constexpr size_t kPnsOffset = 10;
  const auto parse_program_number = [](const auto& uo) -> int {
    int active_program_number = 0;
    constexpr size_t kPnsSlots = 8;
    for (size_t i = 0; i < kPnsSlots; ++i) {
      active_program_number += uo.values[kPnsOffset + i] << i;
    }
    return active_program_number;
  };

  do {
    INTR_ASSIGN_OR_RETURN(auto uo, ReadPartialDiscreteIos(kUoOffset, 20));
    constexpr size_t kSnackSignal = 18;
    if (uo.values[kSnackSignal] == 1) {
      got_snack = true;
    }
    auto active_program_number = parse_program_number(uo);
    if (got_snack) {
      if (active_program_number == program_number) {
        return absl::OkStatus();
      }
    }
    if (absl::Now() > deadline) {
      // Last chance to check if the program was selected.
      if (active_program_number == program_number) {
        // Log so that we see in the logs how often this happens.
        LOG(INFO) << "Program " << program_number << " selected "
                  << absl::Now() - deadline << " after deadline.";
        return absl::OkStatus();
      }
      return absl::DeadlineExceededError(
          absl::StrCat("Failed to select program ", program_number, " in ",
                       absl::FormatDuration(kSelectProgramTimeout),
                       ". Active program number: ", active_program_number));
    }
    // Don't hog the OPC-UA server with polling requests. So sleep for a bit.
    absl::SleepFor(opcua_command_delay_);
  } while (true);
}

absl::Status FanucOpcuaClient::ClearFaults() {
  INTR_ASSIGN_OR_RETURN(
      auto write_response,
      Write(ToggleClearFaultsRequest(holding_register_ui_offset_)));
  if (write_response.response.responseHeader.serviceResult !=
      UA_STATUSCODE_GOOD) {
    LOG(ERROR) << "Failed to toggle on clear faults on OPC server: "
               << UA_StatusCode_name(
                      write_response.response.responseHeader.serviceResult);
    return absl::FailedPreconditionError(
        "unable to toggle clear faults on OPC server");
  }
  // It takes a moment for the clear faults to take effect.
  absl::SleepFor(opcua_command_delay_);
  INTR_ASSIGN_OR_RETURN(write_response,
                        Write(ToggleOffRequest(holding_register_ui_offset_)));
  if (write_response.response.responseHeader.serviceResult !=
      UA_STATUSCODE_GOOD) {
    LOG(ERROR) << "Failed to toggle off clear faults on OPC server"
               << UA_StatusCode_name(
                      write_response.response.responseHeader.serviceResult);
    return absl::FailedPreconditionError(
        "unable to toggle clear faults on OPC server");
  }
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::StartProgram(int program_number) {
  LOG(INFO) << "Starting program " << program_number;

  // PNS STROBE (UI[17]) and the program bits (UI[9:16]) fields must be on
  // during PROD_START (UI[18]) if $SHELL_CFG.$prodstartyp is set to 1. And
  // doesn't matter if $SHELL_CFG.$prodstartyp is set to 0. Therefore we always
  // set it to true.
  // The first write reconnects if needed, since the connection might have gone
  // stale (e.g. after a long motion phase). Repeating it after a reconnect is
  // safe, since PROD_START reacts on the rising edge only.
  INTR_ASSIGN_OR_RETURN(
      auto write_response,
      Write(SelectProgramRequest(program_number, holding_register_ui_offset_,
                                 /*pns_strobe=*/true, /*prod_start=*/true),
            /*reconnect=*/true));
  absl::SleepFor(opcua_command_delay_);
  // PNS STROBE and the program bits (UI[9:16]) fields must stay on until
  // PROD_START is processed.
  INTR_ASSIGN_OR_RETURN(
      write_response,
      Write(SelectProgramRequest(program_number, holding_register_ui_offset_,
                                 /*pns_strobe=*/true, /*prod_start=*/false)));
  absl::SleepFor(opcua_command_delay_);

  INTR_ASSIGN_OR_RETURN(write_response,
                        Write(ToggleOffRequest(holding_register_ui_offset_)));
  const auto request = intrinsic::opcua::ReadRequest(kOperationStateNodeId);
  bool program_running = false;
  const auto timeout = absl::Seconds(5);
  const auto deadline = absl::Now() + timeout;
  do {
    INTR_ASSIGN_OR_RETURN(auto response, Read(request));
    const uint16_t* operation_state = response.Value<UA_UInt16>();
    if (operation_state == nullptr) {
      return absl::InternalError(
          "Failed to read operation state from OPC server");
    }

    program_running =
        (*operation_state) & static_cast<uint16_t>(OperationState::PROGRUN);
    if (absl::Now() > deadline) {
      // Only check for single step mode if we already exceeded the timeout to
      // not cause unnecessary failures.
      if (IsSingleStepModeOn().value_or(false)) {
        return absl::FailedPreconditionError(
            "Please exit single step mode on the teach pendant before "
            "starting the program.");
      }
      const bool faulted =
          (*operation_state) & static_cast<uint16_t>(OperationState::FAULT);
      if (faulted) {
        return absl::FailedPreconditionError(
            "Robot is faulted. Please clear faults before starting the "
            "program.");
      }
      return absl::DeadlineExceededError(absl::StrCat(
          "Failed to start program '", program_number, "' in ", timeout));
    }
    absl::SleepFor(opcua_command_delay_);
  } while (!program_running);

  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::StopProgram() {
  LOG(INFO) << "Stopping program";
  // Reconnects if needed, since the connection might have gone stale (e.g.
  // after a long motion phase). Repeating the write after a reconnect is safe,
  // since "Cycle Stop" reacts on the rising edge only.
  INTR_ASSIGN_OR_RETURN(
      auto write_response,
      Write(ToggleCycleStopRequest(holding_register_ui_offset_),
            /*reconnect=*/true),
      _ << "Failed to stop program");

  absl::SleepFor(opcua_command_delay_);

  INTR_ASSIGN_OR_RETURN(write_response,
                        Write(ToggleOffRequest(holding_register_ui_offset_)));

  return absl::OkStatus();
}

absl::StatusOr<std::string> FanucOpcuaClient::GetControlBoxVersionString(
    const std::string& controller_ip, uint16_t port, absl::Duration timeout) {
  intrinsic::opcua::OpcuaClient opcua_client(
      absl::StrCat("opc.tcp://", controller_ip, ":", port, kFanucUaServerPath),
      intrinsic::opcua::OpcuaClient::Authentication(), timeout,
      absl::ZeroDuration());
  INTR_RETURN_IF_ERROR(opcua_client.Connect());
  INTR_RETURN_IF_ERROR(opcua_client.KeepConnectionHealthyOrReconnect());
  const auto request = intrinsic::opcua::ReadRequest(kVersionNodeId);
  const auto response = opcua_client.Read(
      request, intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
  if (response.response.responseHeader.serviceResult != UA_STATUSCODE_GOOD) {
    return absl::InternalError(
        absl::StrCat("OPC response is not UA_STATUSCODE_GOOD. It is: ",
                     response.response.responseHeader.serviceResult));
  }

  if (response.response.resultsSize == 0) {
    return absl::InternalError(
        "Failed to read controller version from OPC server: resultsSize is 0");
  }
  const auto version_ua_string = response.Value<UA_String>();
  if (version_ua_string == nullptr) {
    return absl::InternalError(
        "Failed to read controller version from OPC server");
  }

  return intrinsic::opcua::ToString(*version_ua_string);
}

absl::StatusOr<std::vector<FanucOpcuaClient::Alarm>>
FanucOpcuaClient::GetActiveAlarms(bool reconnect) {
  INTR_ASSIGN_OR_RETURN(auto response_alarm,
                        Read(AlarmStateRequest(), reconnect));
  std::vector<Alarm> alarms;
  if (response_alarm.response.results->value.arrayLength > 0) {
    const UA_String* err_ua_string_array = response_alarm.Value<UA_String>();
    if (err_ua_string_array == nullptr) {
      return absl::InternalError(
          "Failed to read active alarms from OPC server");
    }
    for (size_t i = 0; i < response_alarm.response.results->value.arrayLength;
         ++i) {
      UA_String err_ua_string = err_ua_string_array[i];
      if (err_ua_string.length == 0) {
        continue;
      }
      alarms.push_back(
          Alarm{.description = intrinsic::opcua::ToString(err_ua_string)});
    }
  }
  return alarms;
}

absl::StatusOr<std::string> FanucOpcuaClient::GetOperationModeString() {
  const auto request = intrinsic::opcua::ReadRequest(kModeStateNodeId);

  INTR_ASSIGN_OR_RETURN(auto response, Read(request));
  if (!response.response.results->hasValue) {
    return absl::InternalError("Failed to read operation mode from OPC server");
  }
  auto mode_state = response.Value<UA_String>();
  if (mode_state == nullptr) {
    return absl::InternalError("Failed to read operation mode from OPC server");
  }
  return intrinsic::opcua::ToString(*mode_state);
}

absl::StatusOr<intrinsic_proto::icon::ModeOfSafeOperation>
FanucOpcuaClient::GetOperationMode() {
  INTR_ASSIGN_OR_RETURN(const auto mode, GetOperationModeString());
  if (absl::StrContainsIgnoreCase(mode, "Auto")) {
    return intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_AUTOMATIC;
  } else if (absl::StrContainsIgnoreCase(mode, "T1")) {
    return intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_TEACHING_1;
  } else if (absl::StrContainsIgnoreCase(mode, "T2")) {
    return intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_TEACHING_2;
  } else {
    return absl::InternalError(absl::StrCat("Unknown operation mode: ", mode));
  }
}

namespace {

absl::StatusOr<intrinsic::opcua::WriteRequest> CreatePayloadRequest(
    const intrinsic::RobotPayloadBase& payload, OpcuaIndex payload_index_offset,
    double inertia_conversion_factor) {
  constexpr double m2cm = 100;
  const intrinsic::eigenmath::Vector3d tip_t_cog =
      payload.tip_t_cog().translation() * m2cm;

  std::vector<int16_t> array_values(
      kPayloadVariableSize + StringSizeTo16BitWordCount(kPayloadComment.size()),
      0.0);
  // Set the actual payload data. FANUC expects the 32 bit float values as 2
  // 16 bit integers.
  // Note: It is crucial that the payload system variable mapping is
  // consecutive for the following to work!
  array_values[0] = Float32ToLowerInt16Part(payload.mass());
  array_values[1] = Float32ToUpperInt16Part(payload.mass());
  auto mass_float = Convert2Int16ToFloat(&array_values[0]);
  // Sanity check that the conversion to int16 and back works.
  INTR_RET_CHECK_LE(std::abs(mass_float - payload.mass()), 1e-3)
      << "Payload conversion roundtrip failed: " << mass_float << " vs "
      << payload.mass() << ". Please file a bug.";
  array_values[2] = Float32ToLowerInt16Part(tip_t_cog.x());
  array_values[3] = Float32ToUpperInt16Part(tip_t_cog.x());
  array_values[4] = Float32ToLowerInt16Part(tip_t_cog.y());
  array_values[5] = Float32ToUpperInt16Part(tip_t_cog.y());
  array_values[6] = Float32ToLowerInt16Part(tip_t_cog.z());
  array_values[7] = Float32ToUpperInt16Part(tip_t_cog.z());

  // For FANUC, the inertia tensor must be in the flange frame.
  intrinsic::eigenmath::Matrix3d inertia_tensor_in_flange_frame =
      intrinsic::RotateInertiaTensor(payload.inertia(),
                                     payload.tip_t_cog().quaternion());

  inertia_tensor_in_flange_frame.array() *= inertia_conversion_factor;

  // FANUC only supports the diagonal elements of the inertia tensor.
  array_values[8] =
      Float32ToLowerInt16Part(inertia_tensor_in_flange_frame(0, 0));
  array_values[9] =
      Float32ToUpperInt16Part(inertia_tensor_in_flange_frame(0, 0));
  array_values[10] =
      Float32ToLowerInt16Part(inertia_tensor_in_flange_frame(1, 1));
  array_values[11] =
      Float32ToUpperInt16Part(inertia_tensor_in_flange_frame(1, 1));
  array_values[12] =
      Float32ToLowerInt16Part(inertia_tensor_in_flange_frame(2, 2));
  array_values[13] =
      Float32ToUpperInt16Part(inertia_tensor_in_flange_frame(2, 2));
  // This comment will be shown on the teach pendant.
  std::memcpy(array_values.data() + kPayloadVariableSize,
              kPayloadComment.data(), kPayloadComment.size());
  auto payload_req = intrinsic::opcua::WriteRequest(kHoldingRegistersNodeId);
  payload_req.SetArrayValue(0, array_values, payload_index_offset.value());
  return payload_req;
}

}  // namespace

absl::StatusOr<PartialDiscreteIos> FanucOpcuaClient::ReadPartialDiscreteIos(
    OpcuaIndex offset, size_t size) {
  ::intrinsic::opcua::ReadResponse opcua_response;
  auto request = intrinsic::opcua::ReadRequest(kDiscreteInputsNodeId);
  const std::string range_str = FormatIndexRange(offset, size);
  request.request.nodesToRead->indexRange =
      UA_String_fromChars(range_str.c_str());
  INTR_ASSIGN_OR_RETURN(opcua_response, Read(request),
                        _ << "Failed to read discrete inputs");

  if (opcua_response.response.responseHeader.serviceResult !=
          UA_STATUSCODE_GOOD ||
      opcua_response.response.resultsSize == 0 ||
      !opcua_response.response.results->hasValue) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read discrete inputs from OPC server");
  }
  INTR_RET_CHECK_EQ(opcua_response.response.results->value.arrayLength, size);
  std::vector<bool> array_values(
      opcua_response.response.results->value.arrayLength);
  for (int i = 0; i < opcua_response.response.results->value.arrayLength; ++i) {
    array_values[i] = static_cast<UA_Boolean*>(
                          opcua_response.response.results->value.data)[i] != 0;
  }
  return PartialDiscreteIos{.values = array_values, .offset = offset};
}

absl::StatusOr<PartialAnalogIos> FanucOpcuaClient::ReadPartialInputRegisters(
    OpcuaIndex offset, size_t size) {
  ::intrinsic::opcua::ReadResponse opcua_response;
  auto request = intrinsic::opcua::ReadRequest(kInputRegistersNodeId);
  const std::string range_str = FormatIndexRange(offset, size);
  request.request.nodesToRead->indexRange =
      UA_String_fromChars(range_str.c_str());
  INTR_ASSIGN_OR_RETURN(opcua_response, Read(request),
                        _ << "Failed to read input registers");

  if (opcua_response.response.responseHeader.serviceResult !=
          UA_STATUSCODE_GOOD ||
      opcua_response.response.resultsSize == 0 ||
      !opcua_response.response.results->hasValue) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read input registers from OPC server");
  }
  const auto& variant = opcua_response.response.results->value;
  INTR_RET_CHECK_EQ(variant.arrayLength, size);
  auto* src_data = static_cast<uint16_t*>(variant.data);
  std::vector<uint16_t> array_values(src_data, src_data + variant.arrayLength);
  return PartialAnalogIos{.values = array_values, .offset = offset};
}

absl::StatusOr<PartialDiscreteIos> FanucOpcuaClient::ReadPartialCoils(
    OpcuaIndex offset, size_t size) {
  ::intrinsic::opcua::ReadResponse opcua_response;
  auto request = intrinsic::opcua::ReadRequest(kCoilsNodeId);
  const std::string range_str = FormatIndexRange(offset, size);
  request.request.nodesToRead->indexRange =
      UA_String_fromChars(range_str.c_str());
  INTR_ASSIGN_OR_RETURN(opcua_response, Read(request),
                        _ << "Failed to read coils");

  if (opcua_response.response.responseHeader.serviceResult !=
          UA_STATUSCODE_GOOD ||
      opcua_response.response.resultsSize == 0 ||
      !opcua_response.response.results->hasValue) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read coils from OPC server");
  }
  INTR_RET_CHECK_EQ(opcua_response.response.results->value.arrayLength, size);
  std::vector<bool> array_values(
      opcua_response.response.results->value.arrayLength);
  for (int i = 0; i < opcua_response.response.results->value.arrayLength; ++i) {
    array_values[i] = static_cast<UA_Boolean*>(
                          opcua_response.response.results->value.data)[i] != 0;
  }
  return PartialDiscreteIos{.values = array_values, .offset = offset};
}

absl::Status FanucOpcuaClient::WritePartialCoils(
    const PartialDiscreteIos& partial_coils) {
  const OpcuaIndex offset = partial_coils.offset;
  const auto& values = partial_coils.values;

  if (offset.value() < 0 || offset.value() + values.size() > kCoilCount) {
    return absl::OutOfRangeError(absl::StrCat("Valid range is [0,", kCoilCount,
                                              "]. Offset: ", offset.value(),
                                              ", Size: ", values.size()));
  }

  auto request = intrinsic::opcua::WriteRequest(kCoilsNodeId);
  request.SetArrayValue(0, values, offset.value());

  INTR_ASSIGN_OR_RETURN(::intrinsic::opcua::WriteResponse write_response,
                        Write(request), _ << "Failed to write coils");
  if (write_response.response.responseHeader.serviceResult !=
      UA_STATUSCODE_GOOD) {
    absl::string_view add_info = "";
    if (write_response.response.diagnosticInfosSize > 0 &&
        write_response.response.diagnosticInfos->additionalInfo.data !=
            nullptr) {
      add_info = absl::string_view(
          reinterpret_cast<const char*>(
              write_response.response.diagnosticInfos->additionalInfo.data),
          write_response.response.diagnosticInfos->additionalInfo.length);
    }
    return absl::FailedPreconditionError(
        absl::StrCat("Failed to write coils on OPC server: ", add_info));
  }
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::WriteDigitalOutputs(
    PartialDiscreteIos partial_outputs) {
  OpcuaIndex& offset = partial_outputs.offset;
  const auto it = GetAddressRangeMapping().find(
      intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_OUTPUT);
  if (it == GetAddressRangeMapping().end()) {
    return absl::InternalError(
        "Could not find digital outputs range in AddressRangeMapping.");
  }
  const OpcuaIoSource io_source = it->second;
  offset = OpcuaIndex(io_source.start_index + offset.value());
  return WritePartialCoils(partial_outputs);
}

absl::StatusOr<PartialHoldingRegisters>
FanucOpcuaClient::ReadPartialHoldingRegisters(
    std::pair<FanucIndex, FanucIndex> range) {
  ::intrinsic::opcua::ReadResponse opcua_response;
  auto request = intrinsic::opcua::ReadRequest(kHoldingRegistersNodeId);
  INTR_RET_CHECK_LT(range.first, range.second);
  // Defined in FANUC OPCUA manual.
  constexpr FanucIndex kMaxHoldingRegisterAddress(16384);
  INTR_RET_CHECK_LE(range.second, kMaxHoldingRegisterAddress);
  const std::string range_str =
      absl::StrCat(ToOpcuaIndex(range.first).value(), ":",
                   ToOpcuaIndex(range.second).value());
  request.request.nodesToRead->indexRange =
      UA_String_fromChars(range_str.c_str());

  INTR_ASSIGN_OR_RETURN(opcua_response, Read(request),
                        _ << "Failed to read holding registers");

  if (opcua_response.response.responseHeader.serviceResult !=
      UA_STATUSCODE_GOOD) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read holding registers from OPC server");
  }
  if (opcua_response.response.resultsSize == 0) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read holding registers from OPC server");
  }
  if (!opcua_response.response.results->hasValue) {
    return intrinsic::icon::FailedPreconditionError(
        "Failed to read holding registers from OPC server");
  }
  std::vector<int16_t> array_values(
      opcua_response.response.results->value.arrayLength);
  std::memcpy(array_values.data(), opcua_response.response.results->value.data,
              array_values.size() * sizeof(int16_t));
  return PartialHoldingRegisters{.values = array_values,
                                 .offset = ToOpcuaIndex(range.first)};
}

absl::StatusOr<PartialHoldingRegisters>
FanucOpcuaClient::ReadPartialHoldingRegisters() {
  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be set before setting payload.";
  const auto range =
      system_variable_mappings_->ComputeUsedHoldingRegisterRange();
  return ReadPartialHoldingRegisters(range);
}

absl::Status FanucOpcuaClient::WritePartialHoldingRegisters(
    const PartialHoldingRegisters& partial_holding_registers) {
  const OpcuaIndex offset = partial_holding_registers.offset;
  const auto& values = partial_holding_registers.values;
  if (offset.value() >=
      std::numeric_limits<decltype(offset)::ValueType>::max()) {
    return absl::OutOfRangeError(absl::StrCat(
        "Valid offset range is [0, ",
        std::numeric_limits<OpcuaIndex::ValueType>::max() - 1,
        "]. Offset: ", offset.value(), ". Do not pass in negative values."));
  }
  auto payload_req = intrinsic::opcua::WriteRequest(kHoldingRegistersNodeId);
  payload_req.SetArrayValue(0, values, offset.value());

  return WritePartialHoldingRegisters(payload_req);
}

absl::Status FanucOpcuaClient::WritePartialHoldingRegisters(
    const intrinsic::opcua::WriteRequest& request, bool reconnect) {
  INTR_ASSIGN_OR_RETURN(::intrinsic::opcua::WriteResponse write_response,
                        Write(request, reconnect),
                        _ << "Failed to write holding registers");
  if (write_response.response.responseHeader.serviceResult !=
      UA_STATUSCODE_GOOD) {
    absl::string_view addInfo =
        write_response.response.diagnosticInfosSize > 0 &&
                write_response.response.diagnosticInfos->additionalInfo.data !=
                    nullptr
            ? absl::string_view(reinterpret_cast<const char*>(
                                    write_response.response.diagnosticInfos
                                        ->additionalInfo.data),
                                write_response.response.diagnosticInfos
                                    ->additionalInfo.length)
            : absl::string_view("");
    return absl::FailedPreconditionError(absl::StrCat(
        "Failed to write holding registers on OPC server: ", addInfo));
  }
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::CheckPayloadIndex() {
  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be set before setting payload.";
  INTR_ASSIGN_OR_RETURN(
      auto payload_index_mapping,
      system_variable_mappings_->GetMapping(kCurrentPayloadIndexMappingName));

  const OpcuaIndex opcua_payload_index =
      ToOpcuaIndex(payload_index_mapping.address);
  INTR_ASSIGN_OR_RETURN(auto holding_registers, ReadPartialHoldingRegisters());
  INTR_RET_CHECK_GE(holding_registers.values.size(),
                    opcua_payload_index.value() + 1);
  if (holding_registers.values[opcua_payload_index.value()] == 0) {
    return absl::FailedPreconditionError(
        "Could not read payload index from OPC server.");
  }
  if (holding_registers.values[opcua_payload_index.value()] !=
      payload_index_.value()) {
    return absl::FailedPreconditionError(absl::StrCat(
        "Configured payload index ", payload_index_.value(), " != PAYLOAD[",
        holding_registers.values[opcua_payload_index.value()],
        "] call in FANUC program"));
  }
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::SetPayload(
    const intrinsic::RobotPayloadBase& payload) {
  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be set before setting payload.";
  INTR_ASSIGN_OR_RETURN(
      auto payload_mass_mapping,
      system_variable_mappings_->GetMapping(kPayloadMassMappingName));
  INTR_ASSIGN_OR_RETURN(const double inertia_conversion_factor,
                        InertiaConversionFactor(control_box_version_));
  INTR_ASSIGN_OR_RETURN(
      auto payload_req,
      CreatePayloadRequest(payload, ToOpcuaIndex(payload_mass_mapping.address),
                           inertia_conversion_factor));

  // Reconnects if needed, since the connection might have gone stale (e.g.
  // after a long motion phase). Repeating the write after a reconnect is safe,
  // since it only sets absolute values.
  INTR_RETURN_IF_ERROR(
      WritePartialHoldingRegisters(payload_req, /*reconnect=*/true));

  absl::SleepFor(opcua_command_delay_);

  return absl::OkStatus();
}

absl::StatusOr<float> FanucOpcuaClient::GetMaxPayloadMass() {
  INTR_ASSIGN_OR_RETURN(auto holding_registers, ReadPartialHoldingRegisters());

  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be set before reading max payload.";
  INTR_ASSIGN_OR_RETURN(
      auto max_payload_mass_mapping,
      system_variable_mappings_->GetMapping(kMaxPayloadMappingName));

  const OpcuaIndex opcua_payload_index =
      ToOpcuaIndex(max_payload_mass_mapping.address);

  INTR_RET_CHECK_GE(holding_registers.values.size(),
                    opcua_payload_index.value() + 1);
  const auto max_payload_mass_lower_short =
      holding_registers.values[opcua_payload_index.value()];
  const auto max_payload_mass_upper_short =
      holding_registers.values[opcua_payload_index.value() + 1];
  const int32_t max_payload_int32 =
      max_payload_mass_lower_short + (max_payload_mass_upper_short << 16);
  const float max_payload = *reinterpret_cast<const float*>(&max_payload_int32);
  if (max_payload == 0.0f) {
    return absl::OutOfRangeError(absl::StrCat(
        "Max payload at ", max_payload_mass_mapping.address.value(), "/",
        max_payload_mass_mapping.address.value() + 1,
        " is 0. This is likely an error in the "
        "dynamic mapping. Please file a bug."));
  }
  return max_payload;
}

absl::StatusOr<bool> FanucOpcuaClient::IsSingleStepModeOn() {
  INTR_ASSIGN_OR_RETURN(auto holding_registers, ReadPartialHoldingRegisters());

  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be reading single step mode.";
  INTR_ASSIGN_OR_RETURN(
      auto single_step_mapping,
      system_variable_mappings_->GetMapping(kSingleStepMappingName));

  const OpcuaIndex opcua_single_step_index =
      ToOpcuaIndex(single_step_mapping.address);

  INTR_RET_CHECK_GE(holding_registers.values.size(),
                    opcua_single_step_index.value());
  const auto single_step_mode_on =
      holding_registers.values[opcua_single_step_index.value()];
  return single_step_mode_on != 0;
}

absl::StatusOr<bool> FanucOpcuaClient::IsEmergencyStopActive() {
  const auto request = intrinsic::opcua::ReadRequest(kOperationStateNodeId);

  INTR_ASSIGN_OR_RETURN(auto response, Read(request));
  const uint16_t* operation_state = response.Value<UA_UInt16>();
  if (operation_state == nullptr) {
    return absl::InternalError(
        "Failed to read operation state from OPC server");
  }
  return (*operation_state) & static_cast<uint16_t>(OperationState::ESTOP);
}

absl::StatusOr<intrinsic::RobotPayload> FanucOpcuaClient::GetPayload() {
  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings must be set before setting payload.";
  INTR_ASSIGN_OR_RETURN(
      const auto payload_mass_mapping,
      system_variable_mappings_->GetMapping(kPayloadMassMappingName));
  INTR_ASSIGN_OR_RETURN(const auto holding_registers,
                        ReadPartialHoldingRegisters());
  auto current_index = ToOpcuaIndex(payload_mass_mapping.address);
  INTR_RET_CHECK_GE(holding_registers.values.size(),
                    current_index.value() + kPayloadVariableSize);
  const auto payload_mass =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_cog_x =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_cog_y =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_cog_z =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_inertia_xx =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_inertia_yy =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  current_index += OpcuaIndex(2);
  const auto payload_inertia_zz =
      Convert2Int16ToFloat(&holding_registers.values[current_index.value()]);
  const float cm2m = 1e-2;

  const intrinsic::eigenmath::Vector3d cog =
      intrinsic::eigenmath::Vector3d(payload_cog_x, payload_cog_y,
                                     payload_cog_z) *
      cm2m;
  INTR_ASSIGN_OR_RETURN(const auto inertia_conversion_factor,
                        InertiaConversionFactor(control_box_version_));
  return intrinsic::RobotPayload::Create(
      payload_mass, intrinsic::Pose3d(cog),
      (intrinsic::eigenmath::Vector3d(payload_inertia_xx, payload_inertia_yy,
                                      payload_inertia_zz) /
       inertia_conversion_factor)
          .asDiagonal());
}

absl::StatusOr<std::array<float, 6>>
FanucOpcuaClient::CommandedJointPositions() {
  // This is the node containing the commanded joint positions according to
  // FANUC.
  const intrinsic::opcua::ReadRequest request(kCommandedJointPositionsNodeId);

  INTR_ASSIGN_OR_RETURN(auto response_alarm, Read(request),
                        _ << "Failed to read commanded joint positions");
  if (response_alarm.response.resultsSize > 0) {
    const auto err_ua_float_array = response_alarm.Value<UA_Float>();
    std::array<float, 6> joint_positions{};
    if (response_alarm.response.results->value.arrayLength !=
        joint_positions.size()) {
      return absl::InternalError(
          absl::StrCat("Size of received commanded joint positions is ",
                       response_alarm.response.results->value.arrayLength,
                       " but must be ", joint_positions.size()));
    }
    for (int i = 0; i < response_alarm.response.results->value.arrayLength;
         ++i) {
      joint_positions[i] = err_ua_float_array[i];
    }
    INTR_RETURN_IF_ERROR(fanuc::stream_motion::ConvertJointsFromFanuc(
        absl::MakeSpan(joint_positions)));
    return joint_positions;
  }

  return absl::FailedPreconditionError(
      "Failed to read Commanded Joint Positions from OPC server: resultsSize "
      "is 0");
}

absl::Status FanucOpcuaClient::SetupSystemVariableMapping() {
  auto start = absl::Now();
  INTR_RET_CHECK(system_variable_mappings_.has_value())
      << "System variable mappings member must be set before setting it up "
         "on the OPC server.";
  auto request = intrinsic::opcua::WriteRequest(kCommandeNodeId);
  // See manual B-83284EN-2_09 chapter 55.4.
  constexpr absl::string_view kClearAssignments = "CLRASG";
  constexpr absl::string_view kSetAssignments = "SETASG";
  request.SetScalarValue(0, kClearAssignments.data());
  const auto write_response = opcua_client_.Write(
      request, intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
  const UA_StatusCode service_result =
      write_response.response.responseHeader.serviceResult;
  if (service_result != UA_STATUSCODE_GOOD) {
    return absl::FailedPreconditionError(absl::StrCat(
        "Failed to set up system variable mapping (CLRASG) on OPC server ",
        opcua_client_.OpcuaServerAddress(), ": ",
        UA_StatusCode_name(service_result),
        ". Is the FANUC OPC server reachable?"));
  }

  for (const auto& mapping_pair : system_variable_mappings_->Mappings()) {
    const auto& mapping = mapping_pair.second;
    if (!mapping.var_name.has_value()) {
      // If this variable is not supported on this control box version, its not
      // set.
      continue;
    }
    const std::string var_name = *mapping.var_name;
    if (var_name.empty()) {
      return absl::InvalidArgumentError(
          absl::StrCat("FANUC variable name must not be empty"));
    }

    if (absl::StrContains(var_name, " ")) {
      return absl::InvalidArgumentError(absl::StrCat(
          "FANUC variable name '", var_name, "' must not contain space"));
    }
    // See manual B-83284EN-2_09 chapter 55.4
    const std::string command =
        absl::StrCat(kSetAssignments, " ", mapping.address.value(), " ",
                     mapping.size, " ", var_name, " ", mapping.multiplier);
    constexpr size_t kMaxCommandLength =
        128;  // Also see manual B-83284EN-2_09 chapter 55.4
    if (command.size() > kMaxCommandLength) {
      return absl::InvalidArgumentError(absl::StrCat(
          "FANUC variable name '", var_name,
          "' is too long. Max length of full command is ", kMaxCommandLength));
    }
    auto request = intrinsic::opcua::WriteRequest(kCommandeNodeId);
    INTR_RET_CHECK(request.SetScalarValue(0, command.c_str()))
        << "Failed to set assignment on OPC request";
    const auto write_response = opcua_client_.Write(
        request,
        intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
    if (write_response.response.responseHeader.serviceResult !=
        UA_STATUSCODE_GOOD) {
      return absl::FailedPreconditionError(absl::StrCat(
          "Failed to set assignment on OPC server: address: ",
          mapping.address.value(), " size: ", mapping.size,
          " var_name: ", var_name, " multiplier: ", mapping.multiplier));
    }
  }
  LOG(INFO) << "SetupSystemVariableMapping took " << absl::Now() - start;
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::SetupSystemVariableMappingAndClearFlag() {
  // Cleared *before* the setup, so that a connection loss reported by the state
  // callback during the setup is not overwritten.
  bad_connection_since_system_variable_mapping_ = false;
  if (const absl::Status status = SetupSystemVariableMapping(); !status.ok()) {
    bad_connection_since_system_variable_mapping_ = true;
    return status;
  }
  // The state callback reported a connection problem during the setup (e.g. an
  // implicit reconnect by open62541), so parts of the mapping might have been
  // set up on a different connection than the current one.
  if (bad_connection_since_system_variable_mapping_) {
    return absl::UnavailableError(absl::StrCat(
        "Connection to the OPC server ", opcua_client_.OpcuaServerAddress(),
        " changed while setting up the system variable mapping."));
  }
  return absl::OkStatus();
}

absl::Status FanucOpcuaClient::ReconnectAndSetupSystemVariableMapping() {
  LOG_EVERY_N_SEC(WARNING, 10)
      << "Lost connection to OPCUA server. Reconnecting...";
  // We need to fully disconnect before we can reconnect. Otherwise, we will
  // get an error.
  INTR_RETURN_IF_ERROR(opcua_client_.Disconnect());
  INTR_RETURN_IF_ERROR(opcua_client_.Connect());
  // `Disconnect()` sets the flag via the state callback. The helper clears it
  // once the mapping is set up on the new connection.
  return SetupSystemVariableMappingAndClearFlag();
}

absl::StatusOr<bool> FanucOpcuaClient::RestoreSystemVariableMappingIfNeeded(
    bool reconnect) {
  if (!bad_connection_since_system_variable_mapping_) {
    return false;
  }
  // If the client already knows it is disconnected, setting up the mapping on
  // the current connection cannot succeed.
  if (!opcua_client_.IsConnected()) {
    if (!reconnect) {
      return absl::UnavailableError(absl::StrCat(
          "Disconnected from OPC server ", opcua_client_.OpcuaServerAddress(),
          "; cannot restore system variable mapping without reconnecting."));
    }
    INTR_RETURN_IF_ERROR(ReconnectAndSetupSystemVariableMapping());
    return true;
  }
  const absl::Status mapping_status = SetupSystemVariableMappingAndClearFlag();
  if (mapping_status.ok()) {
    return false;
  }
  if (!reconnect) {
    return mapping_status;
  }
  // The connection may be half-open (e.g. the server silently dropped it), in
  // which case requests on the current connection only time out. Only a full
  // reconnect can recover from this.
  LOG_EVERY_N_SEC(WARNING, 10)
      << "Falling back to a full reconnect, since restoring the system "
         "variable mapping after a connection loss failed: "
      << mapping_status;
  INTR_RETURN_IF_ERROR(ReconnectAndSetupSystemVariableMapping())
      << "Full reconnect after failing to restore the system variable mapping ("
      << mapping_status.message() << ") failed";
  return true;
}

template <typename ResponseT>
absl::StatusOr<ResponseT> FanucOpcuaClient::ExecuteWithOptionalReconnect(
    absl::string_view operation_description, bool reconnect,
    absl::FunctionRef<ResponseT(intrinsic::opcua::OpcuaClient&)> send_request) {
  const absl::MutexLock lock(client_lock_);
  INTR_ASSIGN_OR_RETURN(const bool reconnected,
                        RestoreSystemVariableMappingIfNeeded(reconnect));
  ResponseT response = send_request(opcua_client_);
  UA_StatusCode service_result = response.response.responseHeader.serviceResult;
  // Reconnect at most once per call: if the mapping restoration above already
  // did a full reconnect, another one is unlikely to help.
  if (service_result != UA_STATUSCODE_GOOD && reconnect && !reconnected) {
    INTR_RETURN_IF_ERROR(ReconnectAndSetupSystemVariableMapping());
    response = send_request(opcua_client_);
    service_result = response.response.responseHeader.serviceResult;
  }
  if (service_result != UA_STATUSCODE_GOOD) {
    return absl::UnavailableError(
        absl::StrCat("Failed to ", operation_description,
                     " OPC server: ", UA_StatusCode_name(service_result),
                     ". Is the FANUC OPC server reachable on ",
                     opcua_client_.OpcuaServerAddress(), "?"));
  }
  return response;
}

absl::StatusOr<::intrinsic::opcua::ReadResponse> FanucOpcuaClient::Read(
    const intrinsic::opcua::ReadRequest& request, bool reconnect) {
  INTR_ASSIGN_OR_RETURN(
      ::intrinsic::opcua::ReadResponse response,
      ExecuteWithOptionalReconnect<::intrinsic::opcua::ReadResponse>(
          "read from", reconnect,
          [&request](intrinsic::opcua::OpcuaClient& client) {
            return client.Read(
                request,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
          }));
  if (response.response.resultsSize == 0) {
    return absl::InternalError("OPC response size is 0");
  }
  return response;
}

absl::StatusOr<::intrinsic::opcua::WriteResponse> FanucOpcuaClient::Write(
    const intrinsic::opcua::WriteRequest& request, bool reconnect) {
  return ExecuteWithOptionalReconnect<::intrinsic::opcua::WriteResponse>(
      "write to", reconnect, [&request](intrinsic::opcua::OpcuaClient& client) {
        return client.Write(
            request,
            intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
      });
}

absl::StatusOr<std::vector<int16_t>> MappingAccessor::GetValue(
    absl::string_view mapping_name, std::optional<size_t> mapping_size,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_RET_CHECK(opcua_client_.GetSystemVariableMappings().has_value())
      << "System variable mappings must be set before reading " << mapping_name;
  INTR_ASSIGN_OR_RETURN(
      auto mapping,
      opcua_client_.GetSystemVariableMappings()->GetMapping(mapping_name));
  if (mapping_size.has_value() && mapping.size != *mapping_size) {
    return absl::InvalidArgumentError(absl::StrCat("Mapping size must be ",
                                                   *mapping_size, ", got ",
                                                   mapping.size, " instead."));
  }
  if (!mapping.var_name.has_value()) {
    return intrinsic::icon::UnavailableError(
        absl::StrCat("Value '", mapping_name,
                     "' does not exist on this controller version."));
  }
  const OpcuaIndex opcua_payload_index = ToOpcuaIndex(mapping.address);
  PartialHoldingRegisters holding_registers;
  // Using a pointer so that we can save a copy-operation of the holding
  // registers if they are provided.
  const std::vector<int16_t>* holding_registers_ptr = nullptr;
  if (partial_holding_registers.has_value()) {
    holding_registers_ptr = &(*partial_holding_registers);
  } else {
    INTR_ASSIGN_OR_RETURN(holding_registers,
                          opcua_client_.ReadPartialHoldingRegisters());
    holding_registers_ptr = &holding_registers.values;
  }
  INTR_RET_CHECK_GE(holding_registers_ptr->size(),
                    opcua_payload_index.value() + 1);
  return std::vector<int16_t>(
      &(*holding_registers_ptr)[opcua_payload_index.value()],
      &(*holding_registers_ptr)[opcua_payload_index.value()] + mapping.size);
}

absl::StatusOr<int16_t> MappingAccessor::Get16BitInteger(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/1,
                                              partial_holding_registers));
  INTR_RET_CHECK_EQ(values.size(), 1);
  return values[0];
}

absl::StatusOr<uint32_t> MappingAccessor::Get32BitUnsignedInteger(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/2,
                                              partial_holding_registers));
  INTR_RET_CHECK_EQ(values.size(), 2);
  return Convert2Int16ToUInt32(values.data());
}

absl::StatusOr<int32_t> MappingAccessor::Get32BitInteger(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/2,
                                              partial_holding_registers));
  INTR_RET_CHECK_EQ(values.size(), 2);
  return Convert2Int16ToInt32(values.data());
}

absl::StatusOr<std::string> MappingAccessor::GetString(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/{},
                                              partial_holding_registers));
  auto result = std::string(reinterpret_cast<const char*>(values.data()),
                            values.size() * 2);  // 16 bit words
  if (!result.empty() && result.ends_with('\0')) {
    // If the actual string has odd length, there is one extra 0-byte at the
    // end. We remove it.
    result.pop_back();
  }
  return result;
}

absl::StatusOr<intrinsic::Pose3d> MappingAccessor::GetFrame(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/{},
                                              partial_holding_registers));
  return Convert12Int16ToPose3d(values);
}

absl::StatusOr<float> MappingAccessor::Get32BitFloat(
    absl::string_view mapping_name,
    const std::optional<std::vector<int16_t>>& partial_holding_registers) {
  INTR_ASSIGN_OR_RETURN(auto values, GetValue(mapping_name, /*mapping_size=*/2,
                                              partial_holding_registers));
  INTR_RET_CHECK_EQ(values.size(), 2);
  return Convert2Int16ToFloat(values.data());
}

absl::Status FanucOpcuaClient::SetCycleDuration(absl::Duration cycle_duration) {
  INTR_ASSIGN_OR_RETURN(
      const SystemVariableMapping cycle_duration_mapping,
      GetSystemVariableMappings()->GetMapping(kCycleDurationMappingName));
  std::vector<int16_t> values = {
      static_cast<int16_t>(absl::ToInt64Milliseconds(cycle_duration))};
  return WritePartialHoldingRegisters(
      {values, ToOpcuaIndex(cycle_duration_mapping.address)});
}

absl::Status MappingAccessor::Write16BitInteger(absl::string_view mapping_name,
                                                int16_t value) {
  INTR_RET_CHECK(opcua_client_.GetSystemVariableMappings().has_value())
      << "System variable mappings must be set before setting " << mapping_name;
  INTR_ASSIGN_OR_RETURN(
      auto mapping,
      opcua_client_.GetSystemVariableMappings()->GetMapping(mapping_name));
  if (mapping.size != 1) {
    return absl::InvalidArgumentError(
        absl::StrCat("Mapping size must be 1 for 16 bit integer, got ",
                     mapping.size, " instead."));
  }
  PartialHoldingRegisters partial_holding_registers;
  std::vector<int16_t> values = {value};

  return opcua_client_.WritePartialHoldingRegisters(
      {values, ToOpcuaIndex(mapping.address)});
}

absl::Status MappingAccessor::WriteString(absl::string_view mapping_name,
                                          absl::string_view value) {
  INTR_RET_CHECK(opcua_client_.GetSystemVariableMappings().has_value())
      << "System variable mappings must be set before setting " << mapping_name;
  INTR_ASSIGN_OR_RETURN(
      auto mapping,
      opcua_client_.GetSystemVariableMappings()->GetMapping(mapping_name));
  if (StringSizeTo16BitWordCount(value.size()) > mapping.size) {
    return absl::InvalidArgumentError(absl::StrCat(
        "String size ", value.size(), " is too large for mapping ",
        mapping_name, " with size ", mapping.size, " 16-bit words"));
  }
  PartialHoldingRegisters partial_holding_registers;
  std::vector<int16_t> values(mapping.size, 0);
  std::memcpy(values.data(), value.data(), value.size());

  return opcua_client_.WritePartialHoldingRegisters(
      {values, ToOpcuaIndex(mapping.address)});
}

class GeneratePartialHoldingRegistersVisitor {
 public:
  GeneratePartialHoldingRegistersVisitor(std::vector<int16_t>& values,
                                         const SystemVariableMapping& mapping)
      : values_(values), mapping_(mapping) {}

  absl::Status operator()(int16_t value) {
    if (mapping_.size != 1) {
      return absl::InvalidArgumentError(
          absl::StrCat("Mapping size must be 1 for 16-bit integer, got ",
                       mapping_.size, " instead."));
    }
    values_.push_back(value);
    return absl::OkStatus();
  }

  absl::Status operator()(int32_t value) {
    if (mapping_.size != 2) {
      return absl::InvalidArgumentError(
          absl::StrCat("Mapping size must be 2 for 32-bit integer, got ",
                       mapping_.size, " instead."));
    }
    values_.push_back(value);
    values_.push_back(value >> 16);
    return absl::OkStatus();
  }

  absl::Status operator()(float value) {
    if (mapping_.size != 2) {
      return absl::InvalidArgumentError(
          absl::StrCat("Mapping size must be 2 for 32-bit float, got ",
                       mapping_.size, " instead."));
    }
    values_.push_back(Float32ToLowerInt16Part(value));
    values_.push_back(Float32ToUpperInt16Part(value));
    return absl::OkStatus();
  }

  absl::Status operator()(const std::string& value) {
    auto start_index = values_.size();
    if (StringSizeTo16BitWordCount(value.size()) > mapping_.size) {
      return absl::InvalidArgumentError(absl::StrCat(
          "String size ", value.size(), " is too large for mapping ",
          mapping_.var_name.value_or(kNoVariableSet.data()), " with size ",
          mapping_.size, " 16-bit words"));
    }
    values_.resize(values_.size() + mapping_.size);
    std::memcpy(values_.data() + start_index, value.data(), value.size());
    return absl::OkStatus();
  }

 private:
  std::vector<int16_t>& values_;
  const SystemVariableMapping& mapping_;
};

absl::StatusOr<std::vector<PartialHoldingRegisters>>
FanucOpcuaClient::GeneratePartialHoldingRegistersBatches(
    const absl::flat_hash_map<std::string, SystemVariableValue>&
        mapping_name_and_values) const {
  std::map<OpcuaIndex, std::pair<SystemVariableMapping, SystemVariableValue>>
      mappings_by_index;
  for (const auto& [mapping_name, value] : mapping_name_and_values) {
    auto mapping = system_variable_mappings_->GetMapping(mapping_name);
    if (!mapping.ok()) {
      LOG(ERROR) << "Failed to get mapping for " << mapping_name << ": "
                 << mapping.status();
      continue;
    }
    mappings_by_index[ToOpcuaIndex(mapping->address)] =
        std::make_pair(*mapping, value);
  }
  std::vector<PartialHoldingRegisters> batches;
  std::vector<int16_t> values;
  OpcuaIndex current_batch_starting_index = mappings_by_index.begin()->first;
  OpcuaIndex previous_last_index(0);
  for (const auto& [index, mapping_and_value] : mappings_by_index) {
    auto& [mapping, value] = mapping_and_value;
    if (previous_last_index + OpcuaIndex(1) != index && !values.empty()) {
      batches.push_back({values, current_batch_starting_index});
      current_batch_starting_index = index;
      values.clear();
    }
    GeneratePartialHoldingRegistersVisitor visitor(values, mapping);
    INTR_RETURN_IF_ERROR(std::visit(visitor, value));
    previous_last_index = index + OpcuaIndex(mapping.size - 1);
  }
  if (!values.empty()) {
    batches.push_back({values, current_batch_starting_index});
  }
  return batches;
}

absl::StatusOr<absl::Duration> FanucOpcuaClient::GetCycleDuration() {
  MappingAccessor accessor(*this);
  INTR_ASSIGN_OR_RETURN(const int16_t cycle_duration,
                        accessor.Get16BitInteger(kCycleDurationMappingName));
  return absl::Milliseconds(cycle_duration);
}

absl::StatusOr<absl::Duration> FanucOpcuaClient::GetRobotControlBoxUptime(
    absl::Duration resolution) {
  MappingAccessor accessor(*this);
  if (resolution <= absl::ZeroDuration()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Resolution must > 0. Actual: ", resolution));
  }

  INTR_ASSIGN_OR_RETURN(
      auto robot_controller_uptime,
      accessor.Get32BitUnsignedInteger(kFastClockSystemMappingName));
  auto robot_controller_uptime_duration =
      static_cast<uint64_t>(robot_controller_uptime) * resolution;
  return robot_controller_uptime_duration;
}

}  // namespace fanuc
