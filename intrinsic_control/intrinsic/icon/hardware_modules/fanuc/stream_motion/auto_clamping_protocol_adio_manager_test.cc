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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/hardware/opcua/opcua_client.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/interfaces/adio.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller_utils.h"
#include "intrinsic/icon/hal/proto/hardware_module_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/proto/parse_text_proto.h"

namespace intrinsic::icon::hardware_interface_traits {
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOStatus,
                                 intrinsic_fbs::BuildDIOStatus,
                                 "intrinsic_fbs.DigitalInputStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOCommand,
                                 intrinsic_fbs::BuildDIOCommand,
                                 "intrinsic_fbs.DigitalOutputCommand")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::AIOStatus,
                                 intrinsic_fbs::BuildAIOStatus,
                                 "intrinsic_fbs.AnalogInputStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::AIOCommand,
                                 intrinsic_fbs::BuildAIOCommand,
                                 "intrinsic_fbs.AnalogOutputCommand")
}  // namespace intrinsic::icon::hardware_interface_traits

namespace fanuc::stream_motion {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;

TEST(AutoClampingProtocolAdioManagerTest, CanCreateManager) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config;
  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));
  EXPECT_NE(manager, nullptr);
}

TEST(AutoClampingProtocolAdioManagerTest, UpdateInputsFromOpcua) {
  const auto port = tsl::net::PickUnusedPortOrDie();

  ASSERT_OK_AND_ASSIGN(const auto server, FanucOpcuaServer::Create(port));
  intrinsic::opcua::OpcuaClient opcua_raw_client(
      absl::StrCat("opc.tcp://localhost:", port, "/FANUC/NanoUAServer"),
      intrinsic::opcua::OpcuaClient::Authentication(), absl::Seconds(5));
  ASSERT_OK(opcua_raw_client.Connect());

  // Setup DI[1] = true, DI[2] = true.
  // Digital inputs block 1 starting at index 1, mask 0b11 (DI[1] and DI[2]).
  constexpr int kInputBlock1Index = 1;
  constexpr int kInputBlock1Mask = 0b11;

  {
    const char* kDiscreteInputsNodeId = "ns=1;i=301";
    intrinsic::opcua::WriteRequest req(kDiscreteInputsNodeId);
    std::vector<bool> values(100, false);
    auto offset =
        fanuc::ToOpcuaIndex(fanuc::FanucIndex(kInputBlock1Index)).value();
    values[offset + 0] = true;
    values[offset + 1] = true;
    req.SetArrayValue(0, values, 0);
    ASSERT_EQ(
        opcua_raw_client
            .Write(
                req,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult,
        UA_STATUSCODE_GOOD);
  }

  ASSERT_OK_AND_ASSIGN(const auto system_variable_mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           /*address_start=*/FanucIndex(1),
                           /*payload_index=*/FanucIndex(1)));
  ASSERT_OK_AND_ASSIGN(
      auto client,
      FanucOpcuaClient::Create(
          "localhost", /*opcua_command_delay=*/absl::Seconds(0.1),
          /*payload_index=*/FanucIndex(1), system_variable_mappings,
          FanucControlBoxVersion::kR30iBPlus, port));

  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config =
      ParseTextProtoOrDie(
          absl::StrCat(
              R"pb(
                input_block_configs {
                  key: "input"
                  value { register_type: DIGITAL_INPUT index:)pb",
              kInputBlock1Index, R"pb(
                mask:)pb",
              kInputBlock1Mask, R"pb(
                }
                }
  )pb"));

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));
  manager->UpdateAllBlockTimestamps(absl::Now());

  ASSERT_OK(manager->UpdateInputsNonRealtime(client));

  // Verify the values are NOT yet written to shared memory (as
  // ReadInputsFromOpcuaBuffer hasn't been called).
  ASSERT_OK_AND_ASSIGN(
      const auto handle,
      registry.GetInterfaceHandle<intrinsic_fbs::DIOStatus>("input"));
  ASSERT_EQ(handle->signals()->size(), 2);
  EXPECT_EQ(handle->signals()->Get(0)->value(), false);
  EXPECT_EQ(handle->signals()->Get(1)->value(), false);

  // Copy from buffer to shared memory.
  EXPECT_OK(manager->ReadInputsFromOpcuaBuffer());

  // Now the values should match OPC UA.
  EXPECT_EQ(handle->signals()->Get(0)->value(), true);
  EXPECT_EQ(handle->signals()->Get(1)->value(), true);
}

TEST(AutoClampingProtocolAdioManagerTest, UpdateAnalogInputsFromOpcua) {
  const auto port = tsl::net::PickUnusedPortOrDie();

  ASSERT_OK_AND_ASSIGN(const auto server, FanucOpcuaServer::Create(port));
  intrinsic::opcua::OpcuaClient opcua_raw_client(
      absl::StrCat("opc.tcp://localhost:", port, "/FANUC/NanoUAServer"),
      intrinsic::opcua::OpcuaClient::Authentication(), absl::Seconds(5));
  ASSERT_OK(opcua_raw_client.Connect());

  // Set AI[3] = 43.
  constexpr int kAnalogInputIndex = 3;

  {
    const char* kInputRegistersNodeId = "ns=1;i=303";
    intrinsic::opcua::WriteRequest req(kInputRegistersNodeId);
    std::vector<uint16_t> values = {43};
    auto offset = 2000 + kAnalogInputIndex - 1;
    req.SetArrayValue(0, values, offset);
    auto response = opcua_raw_client.Write(
        req, intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
    ASSERT_EQ(response.response.responseHeader.serviceResult,
              UA_STATUSCODE_GOOD);
    ASSERT_EQ(response.response.resultsSize, 1);
    ASSERT_EQ(response.response.results[0], UA_STATUSCODE_GOOD);
  }

  ASSERT_OK_AND_ASSIGN(const auto system_variable_mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           /*address_start=*/FanucIndex(1),
                           /*payload_index=*/FanucIndex(1)));
  ASSERT_OK_AND_ASSIGN(
      auto client,
      FanucOpcuaClient::Create(
          "localhost", /*opcua_command_delay=*/absl::Seconds(0.1),
          /*payload_index=*/FanucIndex(1), system_variable_mappings,
          FanucControlBoxVersion::kR30iBPlus, port));

  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig
      config =
          ParseTextProtoOrDie(
              absl::StrCat(
                  R"pb(
                    input_block_configs {
                      key: "analog_input"
                      value { register_type: ANALOG_INPUT index:)pb",
                  kAnalogInputIndex, R"pb(
                     mask: 1
                    }
                                         }
  )pb"));

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));
  manager->UpdateAllBlockTimestamps(absl::Now());

  ASSERT_OK(manager->UpdateInputsNonRealtime(client));

  // Verify the values are NOT yet written to shared memory (as
  // ReadInputsFromOpcuaBuffer hasn't been called).
  ASSERT_OK_AND_ASSIGN(
      const auto handle,
      registry.GetInterfaceHandle<intrinsic_fbs::AIOStatus>("analog_input"));
  ASSERT_EQ(handle->signals()->size(), 1);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(0)->value(), 0.0);

  // Copy from buffer to shared memory.
  EXPECT_OK(manager->ReadInputsFromOpcuaBuffer());

  // Now the values should match OPC UA (43.0).
  EXPECT_DOUBLE_EQ(handle->signals()->Get(0)->value(), 43.0);
}

TEST(AutoClampingProtocolAdioManagerTest, UpdateMultipleAnalogInputsFromOpcua) {
  const auto port = tsl::net::PickUnusedPortOrDie();

  ASSERT_OK_AND_ASSIGN(const auto server, FanucOpcuaServer::Create(port));
  intrinsic::opcua::OpcuaClient opcua_raw_client(
      absl::StrCat("opc.tcp://localhost:", port, "/FANUC/NanoUAServer"),
      intrinsic::opcua::OpcuaClient::Authentication(), absl::Seconds(5));
  ASSERT_OK(opcua_raw_client.Connect());

  // Set AI[3] = 43, AI[4] = 12, AI[5] = 256.
  constexpr int kAnalogInputIndex = 3;

  {
    const char* kInputRegistersNodeId = "ns=1;i=303";
    intrinsic::opcua::WriteRequest req(kInputRegistersNodeId);
    std::vector<uint16_t> values = {43, 12, 256};
    auto offset = 2000 + kAnalogInputIndex - 1;
    req.SetArrayValue(0, values, offset);
    auto response = opcua_raw_client.Write(
        req, intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError);
    ASSERT_EQ(response.response.responseHeader.serviceResult,
              UA_STATUSCODE_GOOD);
    ASSERT_EQ(response.response.resultsSize, 1);
    ASSERT_EQ(response.response.results[0], UA_STATUSCODE_GOOD);
  }

  ASSERT_OK_AND_ASSIGN(const auto system_variable_mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           /*address_start=*/FanucIndex(1),
                           /*payload_index=*/FanucIndex(1)));
  ASSERT_OK_AND_ASSIGN(
      auto client,
      FanucOpcuaClient::Create(
          "localhost", /*opcua_command_delay=*/absl::Seconds(0.1),
          /*payload_index=*/FanucIndex(1), system_variable_mappings,
          FanucControlBoxVersion::kR30iBPlus, port));

  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig
      config =
          ParseTextProtoOrDie(
              absl::StrCat(
                  R"pb(
                    input_block_configs {
                      key: "analog_input"
                      value { register_type: ANALOG_INPUT index:)pb",
                  kAnalogInputIndex, R"pb(
                 mask: 7
                }
                                     }
  )pb"));

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));

  manager->UpdateAllBlockTimestamps(absl::Now());

  ASSERT_OK(manager->UpdateInputsNonRealtime(client));

  ASSERT_OK_AND_ASSIGN(
      const auto handle,
      registry.GetInterfaceHandle<intrinsic_fbs::AIOStatus>("analog_input"));
  ASSERT_EQ(handle->signals()->size(), 3);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(0)->value(), 0.0);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(1)->value(), 0.0);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(2)->value(), 0.0);

  // Copy from buffer to shared memory.
  EXPECT_OK(manager->ReadInputsFromOpcuaBuffer());

  // Verify the values match OPC UA
  EXPECT_DOUBLE_EQ(handle->signals()->Get(0)->value(), 43.0);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(1)->value(), 12.0);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(2)->value(), 256.0);
}

TEST(AutoClampingProtocolAdioManagerTest,
     CreateFailsIfInputRegisterTypeIsUnsupported) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "input"
      value { register_type: STANDARD_OPERATOR_PANEL_INPUT index: 1 mask: 1 }
    }
  )pb");
  EXPECT_THAT(
      AutoClampingProtocolAdioManager::Create(registry, config),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          testing::HasSubstr(
              "not supported in the auto-clamping Stream Motion protocol")));
}

TEST(AutoClampingProtocolAdioManagerTest,
     CreateFailsIfAnalogInputMaskIsNotContiguous) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "input"
      value { register_type: ANALOG_INPUT index: 1 mask: 5 }
    }
  )pb");
  EXPECT_THAT(AutoClampingProtocolAdioManager::Create(registry, config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       testing::HasSubstr("is not contiguous")));
}

TEST(AutoClampingProtocolAdioManagerTest, CreateFailsIfMaskIsNotContiguous) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "input"
      value { register_type: DIGITAL_INPUT index: 1 mask: 5 }
    }
  )pb");
  EXPECT_THAT(AutoClampingProtocolAdioManager::Create(registry, config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       testing::HasSubstr("is not contiguous")));
}

TEST(AutoClampingProtocolAdioManagerTest, CreateFailsIfMaskIsTooLarge) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "input"
      value { register_type: DIGITAL_INPUT index: 1 mask: 65536 }
    }
  )pb");
  EXPECT_THAT(
      AutoClampingProtocolAdioManager::Create(registry, config),
      StatusIs(absl::StatusCode::kInvalidArgument,
               testing::HasSubstr("is invalid. Must be between 1 and 65535")));
}

TEST(AutoClampingProtocolAdioManagerTest,
     CreateFailsIfTooManyBlockConfigsCombined) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  intrinsic_proto::icon::FanucConfig config;
  for (int i = 1; i <= 17; ++i) {
    auto& input_config =
        (*config.mutable_input_block_configs())[absl::StrCat("input_", i)];
    input_config.set_register_type(
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_INPUT);
    input_config.set_index(i);
    input_config.set_mask(1);
  }
  for (int i = 1; i <= 16; ++i) {
    auto& output_config =
        (*config.mutable_output_block_configs())[absl::StrCat("output_", i)];
    output_config.set_register_type(
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_OUTPUT);
    output_config.set_index(i);
    output_config.set_mask(1);
  }
  EXPECT_THAT(AutoClampingProtocolAdioManager::Create(registry, config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       testing::HasSubstr(
                           "Too many configuration blocks: The total number of "
                           "input and output blocks cannot exceed")));
}

TEST(AutoClampingProtocolAdioManagerTest, IsRegisterTypeSupportedWorks) {
  using IOBlockConfig = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  EXPECT_TRUE(AutoClampingProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::DIGITAL_INPUT));
  EXPECT_TRUE(AutoClampingProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::ANALOG_INPUT));
  EXPECT_FALSE(AutoClampingProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::STANDARD_OPERATOR_PANEL_INPUT));
  EXPECT_FALSE(AutoClampingProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::INVALID));
}

TEST(AutoClampingProtocolAdioManagerTest,
     GenerateGpioConfigurationWorksForDigital) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "my_input"
      value { register_type: DIGITAL_INPUT index: 5 mask: 3 }
    }
    output_block_configs {
      key: "my_output"
      value { register_type: DIGITAL_OUTPUT index: 1 mask: 3 }
    }
  )pb");

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));

  ASSERT_OK_AND_ASSIGN(const auto gpio_config,
                       manager->GenerateGpioConfiguration());

  // Output block always comes first.
  EXPECT_EQ(gpio_config[0].command_type,
            GpioCommandTypeAutoClampingProtocol::kIoCmd);
  EXPECT_EQ(gpio_config[0].gpio_type,
            GpioTypeAutoClampingProtocol::kDigitalOutput);
  EXPECT_EQ(gpio_config[0].start, 1);
  EXPECT_EQ(gpio_config[0].length, 2);

  EXPECT_EQ(gpio_config[1].command_type,
            GpioCommandTypeAutoClampingProtocol::kIoState);
  EXPECT_EQ(gpio_config[1].gpio_type,
            GpioTypeAutoClampingProtocol::kDigitalInput);
  EXPECT_EQ(gpio_config[1].start, 5);
  EXPECT_EQ(gpio_config[1].length, 2);

  for (size_t i = 2; i < kMaxGpioConfigs; ++i) {
    EXPECT_EQ(gpio_config[i].command_type,
              GpioCommandTypeAutoClampingProtocol::kNone);
  }
}

TEST(AutoClampingProtocolAdioManagerTest,
     GenerateGpioConfigurationWorksForAnalog) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "my_input"
      value { register_type: ANALOG_INPUT index: 2 mask: 1 }
    }
    output_block_configs {
      key: "my_output"
      value { register_type: ANALOG_OUTPUT index: 3 mask: 1 }
    }
  )pb");

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));

  ASSERT_OK_AND_ASSIGN(const auto gpio_config,
                       manager->GenerateGpioConfiguration());

  // Output block always comes first.
  EXPECT_EQ(gpio_config[0].command_type,
            GpioCommandTypeAutoClampingProtocol::kIoCmd);
  EXPECT_EQ(gpio_config[0].gpio_type,
            GpioTypeAutoClampingProtocol::kAnalogOutput);
  EXPECT_EQ(gpio_config[0].start, 3);
  EXPECT_EQ(gpio_config[0].length, 1);

  EXPECT_EQ(gpio_config[1].command_type,
            GpioCommandTypeAutoClampingProtocol::kIoState);
  EXPECT_EQ(gpio_config[1].gpio_type,
            GpioTypeAutoClampingProtocol::kAnalogInput);
  EXPECT_EQ(gpio_config[1].start, 2);
  EXPECT_EQ(gpio_config[1].length, 1);

  for (size_t i = 2; i < kMaxGpioConfigs; ++i) {
    EXPECT_EQ(gpio_config[i].command_type,
              GpioCommandTypeAutoClampingProtocol::kNone);
  }
}

TEST(AutoClampingProtocolAdioManagerTest,
     ReadInputsAndSetOutputsFromPacketWorksForDigital) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "my_dig_input"
      value { register_type: DIGITAL_INPUT index: 5 mask: 3 }
    }
    output_block_configs {
      key: "my_dig_output"
      value { register_type: DIGITAL_OUTPUT index: 1 mask: 3 }
    }
  )pb");

  constexpr int offset = 0;

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));

  ASSERT_OK_AND_ASSIGN(
      auto dig_out_handle,
      registry.GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
          "my_dig_output"));
  ASSERT_EQ(dig_out_handle->signals()->size(), 2);
  dig_out_handle->mutable_signals()->GetMutableObject(0)->mutate_value(true);
  dig_out_handle->mutable_signals()->GetMutableObject(1)->mutate_value(false);
  std::array<uint8_t, kMaxIoBufferLength> io_command{};
  EXPECT_OK(manager->SetOutputs(io_command));

  EXPECT_EQ(io_command[offset], 1);
  EXPECT_EQ(io_command[offset + 1], 0);
  EXPECT_EQ(io_command[offset + 2], 0);
  EXPECT_EQ(io_command[offset + 3], 0);

  std::array<uint8_t, kMaxIoBufferLength> io_status{};
  io_status[offset] = 2;
  io_status[offset + 1] = 0;
  io_status[offset + 2] = 0;
  io_status[offset + 3] = 0;

  EXPECT_OK(manager->ReadInputs(io_status));

  ASSERT_OK_AND_ASSIGN(
      const auto dig_in_handle,
      registry.GetInterfaceHandle<intrinsic_fbs::DIOStatus>("my_dig_input"));
  ASSERT_EQ(dig_in_handle->signals()->size(), 2);
  EXPECT_EQ(dig_in_handle->signals()->Get(0)->value(), false);
  EXPECT_EQ(dig_in_handle->signals()->Get(1)->value(), true);
}

TEST(AutoClampingProtocolAdioManagerTest,
     ReadInputsAndSetOutputsFromPacketWorksForAnalog) {
  const intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  ASSERT_OK_AND_ASSIGN(
      const auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);

  const intrinsic_proto::icon::FanucConfig config = ParseTextProtoOrDie(R"pb(
    input_block_configs {
      key: "my_analog_input"
      value { register_type: ANALOG_INPUT index: 3 mask: 7 }
    }
    output_block_configs {
      key: "my_analog_output"
      value { register_type: ANALOG_OUTPUT index: 2 mask: 7 }
    }
  )pb");

  constexpr int offset = 0;

  ASSERT_OK_AND_ASSIGN(
      const auto manager,
      AutoClampingProtocolAdioManager::Create(registry, config));

  ASSERT_OK_AND_ASSIGN(
      auto analog_out_handle,
      registry.GetMutableInterfaceHandle<intrinsic_fbs::AIOCommand>(
          "my_analog_output"));

  ASSERT_EQ(analog_out_handle->signals()->size(), 3);
  analog_out_handle->mutable_signals()->GetMutableObject(0)->mutate_value(12.0);
  analog_out_handle->mutable_signals()->GetMutableObject(1)->mutate_value(15.0);
  analog_out_handle->mutable_signals()->GetMutableObject(2)->mutate_value(
      180.0);

  std::array<uint8_t, kMaxIoBufferLength> io_command{};
  EXPECT_OK(manager->SetOutputs(io_command));

  int16_t written_val_0, written_val_1, written_val_2, written_padding;
  std::memcpy(&written_val_0, &io_command[offset], sizeof(int16_t));
  std::memcpy(&written_val_1, &io_command[offset + 2], sizeof(int16_t));
  std::memcpy(&written_val_2, &io_command[offset + 4], sizeof(int16_t));
  std::memcpy(&written_padding, &io_command[offset + 6], sizeof(int16_t));

  EXPECT_EQ(written_val_0, 12);
  EXPECT_EQ(written_val_1, 15);
  EXPECT_EQ(written_val_2, 180);
  EXPECT_EQ(written_padding, 0);

  std::array<uint8_t, kMaxIoBufferLength> io_status{};
  int16_t input_val_0 = 43;
  int16_t input_val_1 = -10;
  int16_t input_val_2 = 256;
  int16_t input_padding = 0;
  std::memcpy(&io_status[offset], &input_val_0, sizeof(int16_t));
  std::memcpy(&io_status[offset + 2], &input_val_1, sizeof(int16_t));
  std::memcpy(&io_status[offset + 4], &input_val_2, sizeof(int16_t));
  std::memcpy(&io_status[offset + 6], &input_padding, sizeof(int16_t));

  EXPECT_OK(manager->ReadInputs(io_status));

  ASSERT_OK_AND_ASSIGN(
      const auto analog_in_handle,
      registry.GetInterfaceHandle<intrinsic_fbs::AIOStatus>("my_analog_input"));

  ASSERT_EQ(analog_in_handle->signals()->size(), 3);
  EXPECT_FLOAT_EQ(analog_in_handle->signals()->Get(0)->value(), 43.0f);
  EXPECT_FLOAT_EQ(analog_in_handle->signals()->Get(1)->value(), -10.0f);
  EXPECT_FLOAT_EQ(analog_in_handle->signals()->Get(2)->value(), 256.0f);
}

}  // namespace
}  // namespace fanuc::stream_motion
