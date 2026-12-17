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

#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/memory/memory.h"
#include "absl/status/statusor.h"
#include "intrinsic/hardware/opcua/opcua_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/util/status/ret_check.h"
#include "open62541/types.h"

namespace fanuc {

// Constants in this function are taken from the real FANUC OPCUA server. Most
// of them can also be found in the OPCUA server documentation
// (B-83284EN-2/09, chapter 55.2.3).
absl::StatusOr<std::unique_ptr<FanucOpcuaServer>>
fanuc::FanucOpcuaServer::Create(uint16_t port) {
  auto server = absl::WrapUnique(new FanucOpcuaServer(port));
  intrinsic::opcua::OpcuaServer& opcua_server = *server->opcua_server_;

  uint16_t ns2_index =
      opcua_server.AddNamespace("http://fanuc.com/uaToolkitEmbedded");
  INTR_RET_CHECK_EQ(ns2_index, 2);

  auto [status, robot_information_node] =
      opcua_server.AddObjectNode("RobotInformation", 1);
  INTR_RET_CHECK_EQ(status, UA_STATUSCODE_GOOD);

  const auto [status_modbus_node, modbus_node] =
      opcua_server.AddObjectNode(300, "Modbus", 1);
  INTR_RET_CHECK_EQ(status_modbus_node, UA_STATUSCODE_GOOD);

  const auto [status_command_node, command_node] =
      opcua_server.AddStringVariableNode(
          {.node_id = uint32_t{305},
           .display_name = "Command",
           .ns_index = 1,
           .parent_node = modbus_node},
          "Write command at here !!!!"  // This is the actual value on the
                                        // FANUC OPCUA server.
      );
  INTR_RET_CHECK_EQ(status_command_node, UA_STATUSCODE_GOOD);
  const auto [status_discrete_input_node, discrete_input_node] =
      opcua_server.AddArrayVariableNode({.node_id = uint32_t{301},
                                         .display_name = "DiscreteInput",
                                         .ns_index = 1,
                                         .parent_node = modbus_node},
                                        std::vector<bool>(28000, false));
  INTR_RET_CHECK_EQ(status_discrete_input_node, UA_STATUSCODE_GOOD);
  const auto [status_coils_node, coils_node] =
      opcua_server.AddArrayVariableNode({.node_id = uint32_t{302},
                                         .display_name = "Coils",
                                         .ns_index = 1,
                                         .parent_node = modbus_node},
                                        std::vector<bool>(30000, false));
  INTR_RET_CHECK_EQ(status_coils_node, UA_STATUSCODE_GOOD);
  const auto [status_input_registers_node, input_registers_node] =
      opcua_server.AddArrayVariableNode({.node_id = uint32_t{303},
                                         .display_name = "InputRegisters",
                                         .ns_index = 1,
                                         .parent_node = modbus_node},
                                        std::vector<uint16_t>(4000, 0));
  INTR_RET_CHECK_EQ(status_input_registers_node, UA_STATUSCODE_GOOD);
  const auto [status_holding_registers_node, holding_registers_node] =
      opcua_server.AddArrayVariableNode({.node_id = uint32_t{304},
                                         .display_name = "HoldingRegisters",
                                         .ns_index = 1,
                                         .parent_node = modbus_node},
                                        std::vector<int16_t>(16384, 0));
  INTR_RET_CHECK_EQ(status_holding_registers_node, UA_STATUSCODE_GOOD);

  const auto [status_op_state_node, op_state_node] =
      opcua_server.AddInt16VariableNode(
          {.node_id = std::string("OperationState"),
           .display_name = "OperationState",
           .ns_index = ns2_index,
           .parent_node = robot_information_node},
          static_cast<int16_t>(OperationState::PROGRUN));
  INTR_RET_CHECK_EQ(status_op_state_node, UA_STATUSCODE_GOOD);

  const auto [status_mode_state_node, mode_state_node] =
      opcua_server.AddStringVariableNode(
          {.node_id = std::string("ModeState"),
           .display_name = "ModeState",
           .ns_index = ns2_index,
           .parent_node = robot_information_node},
          "Auto");
  INTR_RET_CHECK_EQ(status_mode_state_node, UA_STATUSCODE_GOOD);

  const auto [status_position_node, position_node] =
      opcua_server.AddArrayVariableNode({.node_id = std::string("Position"),
                                         .display_name = "Position",
                                         .ns_index = ns2_index,
                                         .parent_node = robot_information_node},
                                        std::vector<float>(6, 0.0));
  INTR_RET_CHECK_EQ(status_position_node, UA_STATUSCODE_GOOD);

  const auto [status_alarm_node, alarm_node] =
      opcua_server.AddArrayVariableNode({.node_id = std::string("Alarm"),
                                         .display_name = "Alarm",
                                         .ns_index = ns2_index,
                                         .parent_node = robot_information_node},
                                        std::vector<std::string>(100, ""));
  INTR_RET_CHECK_EQ(status_alarm_node, UA_STATUSCODE_GOOD);

  const auto [status_version_node, version_node] =
      opcua_server.AddStringVariableNode(
          {.node_id = std::string("Version"),
           .display_name = "Version",
           .ns_index = ns2_index,
           .parent_node = robot_information_node},
          "7DF5/53");
  INTR_RET_CHECK_EQ(status_version_node, UA_STATUSCODE_GOOD);

  INTR_RET_CHECK_EQ(opcua_server.StartServerAsync(), UA_STATUSCODE_GOOD);
  return server;
}

}  // namespace fanuc
