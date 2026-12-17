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

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/types.h>

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/strings/substitute.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/hardware/opcua/opcua_client.h"
#include "intrinsic/hardware/opcua/opcua_write_request.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_interface_traits.h"
#include "intrinsic/icon/hal/interfaces/adio.fbs.h"
#include "intrinsic/icon/hal/interfaces/icon_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller_utils.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/hal/proto/hardware_module_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "intrinsic/util/status/ret_check.h"
#include "open62541/types.h"

// Register the interfaces we use.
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

namespace fanuc {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic::icon::RealtimeStatusIs;
using ::testing::HasSubstr;
using IOBlockConfig = ::intrinsic_proto::icon::FanucConfig::IOBlockConfig;
using ::fanuc::stream_motion::GpioTypeStrictProtocol;
using ::fanuc::stream_motion::StrictCommandDoublePrecisionPacket;
using ::fanuc::stream_motion::StrictProtocolAdioManager;
using ::fanuc::stream_motion::StrictStatusPacket;

constexpr size_t kMaxSignalsPerBlock = 16;
constexpr uint16_t kInputBlock1Index = 1;
constexpr uint16_t kInputBlock2Index = 33;
constexpr uint16_t kOutputBlock1Index = 1;
constexpr uint16_t kOutputBlock2Index = 49;
constexpr intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType
    kInputBlock1Type =
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_INPUT;
// Output can be used as input.
constexpr intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType
    kInputBlock2Type =
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_OUTPUT;
constexpr intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType
    kOutputBlock1Type =
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::DIGITAL_OUTPUT;
constexpr intrinsic_proto::icon::FanucConfig_IOBlockConfig_RegisterType
    kOutputBlock2Type =
        intrinsic_proto::icon::FanucConfig::IOBlockConfig::ROBOT_OUTPUT;
constexpr uint16_t kInputBlock1Mask = 0b1101;
constexpr uint16_t kInputBlock2Mask = 0xFF;
constexpr uint16_t kOutputBlock1Mask = 0b1101;
constexpr uint16_t kOutputBlock2Mask = 0xFF;

constexpr absl::Duration kCycleDuration = absl::Seconds(10);
constexpr size_t kBufferSize = 1;
const stream_motion::AdioCycleConfig kCycleConfig{
    .cycle_duration = kCycleDuration, .buffer_size = kBufferSize};

enum class ADIOBlockSetup { kNoIOBlocks, kSingleIIOBlock, kDualIOBlocks };

class StrictProtocolAdioManagerTest : public ::testing::Test {
 protected:
  void ParametrizedSetUp(ADIOBlockSetup block_setup) {
    std::string proto_source_block1 = absl::Substitute(
        R"pb(
          input_block_configs {
            key: "input"
            value { register_type: $0 index: $1 mask: $2 }
          }
          output_block_configs {
            key: "output"
            value { register_type: $3 index: $4 mask: $5 }
          }
        )pb",
        kInputBlock1Type, kInputBlock1Index, kInputBlock1Mask,
        kOutputBlock1Type, kOutputBlock1Index, kOutputBlock1Mask);
    std::string proto_source_block2 = absl::Substitute(
        R"pb(
          input_block_configs {
            key: "input_2"
            value { register_type: $0 index: $1 mask: $2 }
          }
          output_block_configs {
            key: "output_2"
            value { register_type: $3 index: $4 mask: $5 }
          }
        )pb",
        kInputBlock2Type, kInputBlock2Index, kInputBlock2Mask,
        kOutputBlock2Type, kOutputBlock2Index, kOutputBlock2Mask);
    std::string proto_source;
    switch (block_setup) {
      case ADIOBlockSetup::kNoIOBlocks:
        break;
      case ADIOBlockSetup::kSingleIIOBlock:
        absl::StrAppend(&proto_source, proto_source_block1);
        break;
      case ADIOBlockSetup::kDualIOBlocks:
        absl::StrAppend(&proto_source, proto_source_block1,
                        proto_source_block2);
        break;
    }
    ParametrizedSetUp(proto_source);
  }

  void ParametrizedSetUp(absl::string_view proto_source) {
    LOG(INFO) << "Proto source: " << proto_source;
    ParametrizedSetUp(ParseTextProtoOrDie(proto_source));
  }

  void ParametrizedSetUp(const intrinsic_proto::icon::FanucConfig& config) {
    intrinsic_proto::icon::HardwareModuleConfig hwm_config =
        ParseTextProtoOrDie(R"pb(
          name: "my_test_hardware_module"
        )pb");
    memory_namespace_ = intrinsic::icon::UniqueMemoryNamespace();
    ASSERT_OK_AND_ASSIGN(shm_manager_,
                         intrinsic::icon::SharedMemoryManager::Create(
                             memory_namespace_, hwm_config.name()));

    registry_ = intrinsic::icon::HardwareInterfaceRegistry(*shm_manager_);
    ASSERT_OK_AND_ASSIGN(manager_, StrictProtocolAdioManager::Create(
                                       *registry_, config, kCycleConfig));
  }

  void TearDown() override {}

  intrinsic::icon::ModuleConfig module_config_;
  std::unique_ptr<intrinsic::icon::SharedMemoryManager> shm_manager_;
  std::optional<intrinsic::icon::HardwareInterfaceRegistry> registry_;
  intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::IconState>
      icon_state_interface_;
  std::string memory_namespace_;
  std::unique_ptr<StrictProtocolAdioManager> manager_;
};

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfOutputBlockNameIsEmpty) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    output_block_configs {
                      key: ""
                      value { register_type: DIGITAL_OUTPUT index: 1 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Block name cannot be empty.")));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfInputBlockNameIsEmpty) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    input_block_configs {
                      key: ""
                      value { register_type: DIGITAL_INPUT index: 1 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Block name cannot be empty.")));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfInputBlockMaskIsTooLarge) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            input_block_configs {
              key: "input"
              value { register_type: DIGITAL_INPUT index: 1 mask: 65536 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr("Block mask"), HasSubstr("too large"))));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfOutputBlockMaskIsTooLarge) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            input_block_configs {
              key: "output"
              value { register_type: DIGITAL_OUTPUT index: 1 mask: 65536 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr("Block mask"), HasSubstr("too large"))));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfInputBlockMaskIsZero) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    input_block_configs {
                      key: "input"
                      value { register_type: DIGITAL_INPUT index: 1 mask: 0 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("Block mask"), HasSubstr("is zero"))));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfOutputBlockMaskIsZero) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    output_block_configs {
                      key: "input"
                      value { register_type: DIGITAL_OUTPUT index: 1 mask: 0 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("Block mask"), HasSubstr("is zero"))));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfInputBlockIndexIsTooLarge) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            input_block_configs {
              key: "input"
              value { register_type: DIGITAL_INPUT index: 65536 mask: 1 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr("Block index"), HasSubstr("too large"))));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfOutputBlockIndexIsTooLarge) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            output_block_configs {
              key: "output"
              value { register_type: DIGITAL_OUTPUT index: 65536 mask: 1 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr("Block index"), HasSubstr("too large"))));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfInputBlockIndexIsZero) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    input_block_configs {
                      key: "input"
                      value { register_type: DIGITAL_INPUT index: 0 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("Block index"), HasSubstr("zero"))));
}

TEST(StrictProtocolAdioManagerInitTest, CreateFailsIfOutputBlockIndexIsZero) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    output_block_configs {
                      key: "output"
                      value { register_type: DIGITAL_INPUT index: 0 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("Block index"), HasSubstr("zero"))));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfInputRegisterTypeIsInvalid) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    input_block_configs {
                      key: "output"
                      value { register_type: INVALID index: 1 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("invalid register type")));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfOutputRegisterTypeIsInvalid) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(StrictProtocolAdioManager::Create(
                  registry, ParseTextProtoOrDie(R"pb(
                    output_block_configs {
                      key: "output"
                      value { register_type: INVALID index: 1 mask: 1 }
                    }
                  )pb"),
                  kCycleConfig),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("invalid register type")));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfRegisterTypeIsUnsupportedAnalogInput) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            input_block_configs {
              key: "input"
              value { register_type: ANALOG_INPUT index: 1 mask: 1 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr("not supported in the strict Stream Motion protocol")));
}

TEST(StrictProtocolAdioManagerInitTest,
     CreateFailsIfRegisterTypeIsUnsupportedAnalogOutput) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config =
      ParseTextProtoOrDie(R"pb(
        name: "my_test_hardware_module"
      )pb");
  intrinsic::icon::ModuleConfig module_config;
  ASSERT_OK_AND_ASSIGN(
      auto shm_manager,
      intrinsic::icon::SharedMemoryManager::Create(
          intrinsic::icon::UniqueMemoryNamespace(), hwm_config.name()));
  intrinsic::icon::HardwareInterfaceRegistry registry(*shm_manager);
  EXPECT_THAT(
      StrictProtocolAdioManager::Create(
          registry, ParseTextProtoOrDie(R"pb(
            output_block_configs {
              key: "output"
              value { register_type: ANALOG_OUTPUT index: 1 mask: 1 }
            }
          )pb"),
          kCycleConfig),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          HasSubstr("not supported in the strict Stream Motion protocol")));
}

TEST_F(StrictProtocolAdioManagerTest, FixtureWorks) {}

TEST_F(StrictProtocolAdioManagerTest, AnalogInputNaming) {
  ParametrizedSetUp(absl::Substitute(
      R"pb(
        input_block_configs {
          key: "analog_input"
          value {
            register_type: DIGITAL_INPUT
            index: 1
            mask: $0
            analog_conversion { scaling_factor: 1.0 offset: 0.0 }
          }
        }
      )pb",
      0b111101011011111));
  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetInterfaceHandle<intrinsic_fbs::AIOStatus>("analog_input"));

  ASSERT_EQ(handle->signals()->size(), 1);
  EXPECT_STREQ(handle->signals()->Get(0)->name()->c_str(),
               "DIGITAL_INPUT[1-5,7-8,10,12-15]");
}

TEST_F(StrictProtocolAdioManagerTest, ReadInputsWorks) {
  ParametrizedSetUp(ADIOBlockSetup::kSingleIIOBlock);
  StrictStatusPacket status_packet;
  status_packet.read_io_idx = 1;
  status_packet.read_io_mask = kInputBlock1Mask;
  status_packet.read_io_type = GpioTypeStrictProtocol::kDigitalInput;
  status_packet.read_io_value = 0b0111;
  manager_->UpdateAllBlockTimestamps(absl::Now());
  EXPECT_OK(
      manager_->ReadInputs(status_packet, /*check_for_stale_data = */ true));

  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetInterfaceHandle<intrinsic_fbs::DIOStatus>("input"));
  ASSERT_EQ(handle->signals()->size(), 3);
  // Only 3 values are masked. Therefore, the 2nd bit of the value is ignored.
  EXPECT_EQ(handle->signals()->Get(0)->value(), true);
  EXPECT_EQ(handle->signals()->Get(1)->value(), true);
  EXPECT_EQ(handle->signals()->Get(2)->value(), false);
}

TEST_F(StrictProtocolAdioManagerTest, RequestInputsWorks) {
  ParametrizedSetUp(ADIOBlockSetup::kSingleIIOBlock);
  StrictCommandDoublePrecisionPacket command_packet;

  EXPECT_OK(manager_->RequestInputs(command_packet));
  EXPECT_EQ(command_packet.read_io_type, GpioTypeStrictProtocol::kDigitalInput);
  EXPECT_EQ(command_packet.read_io_idx.Load(), 1);
  EXPECT_EQ(command_packet.read_io_mask.Load(), kInputBlock1Mask);
}

TEST_F(StrictProtocolAdioManagerTest,
       RequestAndReadInputsCycleThroughAllBlocks) {
  ParametrizedSetUp(ADIOBlockSetup::kDualIOBlocks);
  StrictCommandDoublePrecisionPacket command_packet;
  manager_->UpdateAllBlockTimestamps(absl::Now());
  EXPECT_OK(manager_->RequestInputs(command_packet));

  size_t i = 0;
  // We do not know the order of the blocks. Identify the input block by the
  // register type.
  if (command_packet.read_io_type ==
      static_cast<GpioTypeStrictProtocol>(kInputBlock1Type)) {
    i = 1;
  }
  for (; i < 20; ++i) {
    StrictCommandDoublePrecisionPacket command_packet;
    EXPECT_OK(manager_->RequestInputs(command_packet));
    StrictStatusPacket status_packet;
    if (i % 2 == 0) {
      status_packet.read_io_idx = kInputBlock1Index;
      status_packet.read_io_mask = kInputBlock1Mask;
      status_packet.read_io_type =
          static_cast<GpioTypeStrictProtocol>(kInputBlock1Type);
    } else {
      status_packet.read_io_idx = kInputBlock2Index;
      status_packet.read_io_mask = kInputBlock2Mask;
      status_packet.read_io_type =
          static_cast<GpioTypeStrictProtocol>(kInputBlock2Type);
    }
    // Set all values to true.
    status_packet.read_io_value = 0xFFFF;
    EXPECT_OK(
        manager_->ReadInputs(status_packet, /*check_for_stale_data = */ true));
  }
}

TEST_F(StrictProtocolAdioManagerTest, ReadInputsReturnsErrorIfBlockIsTooOld) {
  ParametrizedSetUp(ADIOBlockSetup::kDualIOBlocks);
  StrictStatusPacket status_packet;
  status_packet.read_io_idx = 1;
  status_packet.read_io_mask = kInputBlock1Mask;
  status_packet.read_io_type = GpioTypeStrictProtocol::kDigitalInput;
  status_packet.read_io_value = 0b0111;
  manager_->UpdateAllBlockTimestamps(absl::Now() -
                                     (kCycleDuration * (2 + kBufferSize + 1)));
  EXPECT_THAT(
      manager_->ReadInputs(status_packet, /*check_for_stale_data = */ true),
      RealtimeStatusIs(absl::StatusCode::kInternal));
}

TEST_F(StrictProtocolAdioManagerTest, SetOutputsReturnsErrorIfBlockIsTooOld) {
  ParametrizedSetUp(ADIOBlockSetup::kDualIOBlocks);
  StrictCommandDoublePrecisionPacket command_packet;
  manager_->UpdateAllBlockTimestamps(absl::Now() -
                                     (kCycleDuration * (2 + kBufferSize + 1)));
  EXPECT_THAT(manager_->SetOutputs(command_packet),
              RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
}

struct AnalogInputTestParams {
  std::string test_name;
  uint16_t index;
  uint16_t mask;
  intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType register_type;
  double scaling_factor;
  double offset;
  uint16_t raw_io_value;
  double expected_value;
};

class FanucAnalogADIOManagerTest
    : public StrictProtocolAdioManagerTest,
      public ::testing::WithParamInterface<AnalogInputTestParams> {};

TEST_P(FanucAnalogADIOManagerTest, ReadAnalogInputsWorks) {
  const AnalogInputTestParams& params = GetParam();
  ParametrizedSetUp(absl::Substitute(
      R"pb(
        input_block_configs {
          key: "analog_input"
          value {
            register_type: $0
            index: $1
            mask: $2
            analog_conversion { scaling_factor: $3 offset: $4 }
          }
        }
      )pb",
      params.register_type, params.index, params.mask, params.scaling_factor,
      params.offset));
  StrictStatusPacket status_packet;
  status_packet.read_io_idx = params.index;
  status_packet.read_io_mask = params.mask;
  status_packet.read_io_type =
      static_cast<GpioTypeStrictProtocol>(params.register_type);
  status_packet.read_io_value = params.raw_io_value;
  manager_->UpdateAllBlockTimestamps(absl::Now());
  EXPECT_OK(
      manager_->ReadInputs(status_packet, /*check_for_stale_data = */ true));

  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetInterfaceHandle<intrinsic_fbs::AIOStatus>("analog_input"));
  ASSERT_EQ(handle->signals()->size(), 1);
  EXPECT_DOUBLE_EQ(handle->signals()->Get(0)->value(), params.expected_value);
}

INSTANTIATE_TEST_SUITE_P(
    FanucAnalogADIOManagerTest, FanucAnalogADIOManagerTest,
    ::testing::Values(
        AnalogInputTestParams{
            .test_name = "PositiveScaleAndOffset",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.1,
            .offset = 1.0,
            .raw_io_value = 10,
            .expected_value = 2.0,
        },
        AnalogInputTestParams{
            .test_name = "ZeroOffset",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.1,
            .offset = 0.0,
            .raw_io_value = 10,
            .expected_value = 1.0,
        },
        AnalogInputTestParams{
            .test_name = "ZeroScale",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.0,
            .offset = 1.0,
            .raw_io_value = 10,
            .expected_value = 11.0,
        },
        AnalogInputTestParams{
            .test_name = "NegativeOffset",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.1,
            .offset = -1.0,
            .raw_io_value = 10,
            .expected_value = 0.0,
        },
        AnalogInputTestParams{
            .test_name = "NegativeScale",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = -0.1,
            .offset = 1.0,
            .raw_io_value = 10,
            .expected_value = 0.0,
        },
        AnalogInputTestParams{
            .test_name = "ZeroRawValue",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.1,
            .offset = 1.0,
            .raw_io_value = 0,
            .expected_value = 1.0,
        },
        AnalogInputTestParams{
            .test_name = "NegativeResult",
            .index = 1,
            .mask = 0b1111,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 0.1,
            .offset = -2.0,
            .raw_io_value = 10,
            .expected_value = -1.0,
        },
        AnalogInputTestParams{
            .test_name = "DifferentIndex",
            .index = 10,
            .mask = 0b11111111,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .raw_io_value = 100,
            .expected_value = 100.0,
        },
        AnalogInputTestParams{
            .test_name = "MaxRawValue",
            .index = 1,
            .mask = 0xFFFF,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .raw_io_value = 65535,
            .expected_value = 65535.0,
        },
        AnalogInputTestParams{
            .test_name = "MaskWithGaps",  // On bits that are filtered out by
                                          // the mask, the bits are ignored,
                                          // even for analog inputs.
            .index = 1,
            .mask = 0b11010,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .raw_io_value = 0b10111,
            .expected_value = 0b101,
        },
        AnalogInputTestParams{
            .test_name = "ScalingAndOffsetWithGapsInMask",
            .index = 1,
            .mask = 0b11010,
            .register_type = IOBlockConfig::DIGITAL_INPUT,
            .scaling_factor = 2.0,
            .offset = 1.0,
            .raw_io_value = 0b10111,
            .expected_value = 11.0,
        }),
    [](const ::testing::TestParamInfo<FanucAnalogADIOManagerTest::ParamType>&
           info) { return info.param.test_name; });

TEST_F(StrictProtocolAdioManagerTest, SetOutputsWorks) {
  ParametrizedSetUp(ADIOBlockSetup::kSingleIIOBlock);
  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
          "output"));
  ASSERT_EQ(handle->signals()->size(), 3);
  handle->mutable_signals()->GetMutableObject(0)->mutate_value(true);
  handle->mutable_signals()->GetMutableObject(1)->mutate_value(false);
  handle->mutable_signals()->GetMutableObject(2)->mutate_value(true);
  StrictCommandDoublePrecisionPacket command_packet;
  EXPECT_OK(manager_->SetOutputs(command_packet));
  EXPECT_EQ(command_packet.write_io_type,
            GpioTypeStrictProtocol::kDigitalOutput);
  EXPECT_EQ(command_packet.write_io_index.Load(), 1);
  EXPECT_EQ(command_packet.write_io_mask.Load(), kInputBlock1Mask);
}

TEST_F(StrictProtocolAdioManagerTest, SetOutputsCyclesThroughAllBlocks) {
  ParametrizedSetUp(ADIOBlockSetup::kDualIOBlocks);
  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
          "output"));
  ASSERT_OK_AND_ASSIGN(
      auto handle_2,
      registry_->GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
          "output_2"));
  const uint16_t handle1_value = 0b01;
  manager_->UpdateAllBlockTimestamps(absl::Now());
  handle->mutable_signals()->GetMutableObject(0)->mutate_value(true);
  handle->mutable_signals()->GetMutableObject(1)->mutate_value(false);
  const uint16_t handle2_value = 0b10;
  handle_2->mutable_signals()->GetMutableObject(0)->mutate_value(false);
  handle_2->mutable_signals()->GetMutableObject(1)->mutate_value(true);

  StrictCommandDoublePrecisionPacket command_packet;
  EXPECT_OK(manager_->SetOutputs(command_packet));
  size_t i = 0;
  // We do not know the order of the blocks. Identify the output block by the
  // register type.
  if (command_packet.write_io_type ==
      static_cast<GpioTypeStrictProtocol>(kOutputBlock1Type)) {
    i = 1;
  }
  for (; i < 10; ++i) {
    handle->mutable_signals()->GetMutableObject(0)->mutate_value(true);
    StrictCommandDoublePrecisionPacket command_packet;
    EXPECT_OK(manager_->SetOutputs(command_packet));
    if (i % 2 == 0) {
      EXPECT_EQ(command_packet.write_io_type,
                static_cast<GpioTypeStrictProtocol>(kOutputBlock1Type));
      EXPECT_EQ(command_packet.write_io_index.Load(), kOutputBlock1Index);
      EXPECT_EQ(command_packet.write_io_mask.Load(), kOutputBlock1Mask);
      EXPECT_EQ(command_packet.write_io_value.Load(), handle1_value);
    } else {
      EXPECT_EQ(command_packet.write_io_type,
                static_cast<GpioTypeStrictProtocol>(kOutputBlock2Type));
      EXPECT_EQ(command_packet.write_io_index.Load(), kOutputBlock2Index);
      EXPECT_EQ(command_packet.write_io_mask.Load(), kOutputBlock2Mask);
      EXPECT_EQ(command_packet.write_io_value.Load(), handle2_value);
    }
  }
}

struct AnalogOutputTestParams {
  std::string test_name;
  uint16_t index;
  uint16_t mask;
  intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType register_type;
  double scaling_factor;
  double offset;
  double flowstate_value;
  uint16_t expected_raw_io_value;
};

class FanucAnalogOutputADIOManagerTest
    : public StrictProtocolAdioManagerTest,
      public ::testing::WithParamInterface<AnalogOutputTestParams> {};

TEST_P(FanucAnalogOutputADIOManagerTest, SetAnalogOutputsWorks) {
  const AnalogOutputTestParams& params = GetParam();
  ParametrizedSetUp(absl::Substitute(
      R"pb(
        output_block_configs {
          key: "analog_output"
          value {
            register_type: $0
            index: $1
            mask: $2
            analog_conversion { scaling_factor: $3 offset: $4 }
          }
        }
      )pb",
      params.register_type, params.index, params.mask, params.scaling_factor,
      params.offset));
  ASSERT_OK_AND_ASSIGN(
      auto handle,
      registry_->GetMutableInterfaceHandle<intrinsic_fbs::AIOCommand>(
          "analog_output"));
  ASSERT_EQ(handle->signals()->size(), 1);
  handle->mutable_signals()->GetMutableObject(0)->mutate_value(
      params.flowstate_value);
  StrictCommandDoublePrecisionPacket command_packet;
  EXPECT_OK(manager_->SetOutputs(command_packet));
  EXPECT_EQ(command_packet.write_io_type,
            static_cast<GpioTypeStrictProtocol>(params.register_type));
  EXPECT_EQ(command_packet.write_io_index.Load(), params.index);
  EXPECT_EQ(command_packet.write_io_mask.Load(), params.mask);
  EXPECT_EQ(command_packet.write_io_value.Load(), params.expected_raw_io_value);
}

INSTANTIATE_TEST_SUITE_P(
    FanucAnalogOutputADIOManagerTest, FanucAnalogOutputADIOManagerTest,
    ::testing::Values(
        AnalogOutputTestParams{
            .test_name = "PositiveScaleAndOffset",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 10.0,
            .offset = 1.0,
            .flowstate_value = 2.0,
            .expected_raw_io_value = static_cast<uint16_t>((2.0 - 1.0) / 10.0),
        },
        AnalogOutputTestParams{
            .test_name = "ZeroOffset",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 10.0,
            .offset = 0.0,
            .flowstate_value = 2.0,
            .expected_raw_io_value = static_cast<uint16_t>((2.0 + 0.0) / 10.0),
        },
        AnalogOutputTestParams{
            .test_name = "ZeroScale",  // Zero scale means no scaling.
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 0.0,
            .offset = 0.0,
            .flowstate_value = 5.0,
            .expected_raw_io_value = 5,
        },
        AnalogOutputTestParams{
            .test_name = "NegativeOffset",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 10.0,
            .offset = -1.0,
            .flowstate_value = 2.0,
            .expected_raw_io_value = static_cast<uint16_t>((2.0 - -1.0) / 10.0),
        },
        AnalogOutputTestParams{
            .test_name = "NegativeScale",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = -10.0,
            .offset = 0.0,
            .flowstate_value = -50.0,
            .expected_raw_io_value = static_cast<uint16_t>(-50.0 / -10.0),
        },
        AnalogOutputTestParams{
            .test_name = "NegativeScaleAndNegativeOffset",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = -10.0,
            .offset = -20.0,
            .flowstate_value = 10.0,
            .expected_raw_io_value = static_cast<uint16_t>((1.0 - (-2.0)) /
                                                           -10.0),
        },
        AnalogOutputTestParams{
            .test_name = "ZeroFlowstateValue",
            .index = 1,
            .mask = 0xF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 10.0,
            .offset = 1.0,
            .flowstate_value = 0.0,
            .expected_raw_io_value = static_cast<uint16_t>((0.0 - 1.0) / 10.0),
        },
        AnalogOutputTestParams{
            .test_name = "DifferentIndexAndMask",
            .index = 49,
            .mask = 0xFF,
            .register_type = IOBlockConfig::ROBOT_OUTPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .flowstate_value = 100.0,
            .expected_raw_io_value = static_cast<uint16_t>((100.0 - 0.0) / 1.0),
        },
        AnalogOutputTestParams{
            .test_name = "ScaleAndOffsetWithGapsInMask",
            .index = 1,
            .mask = 0b11010,
            .register_type = IOBlockConfig::ROBOT_OUTPUT,
            .scaling_factor = 2.0,
            .offset = 1.0,
            .flowstate_value = 7.0,
            .expected_raw_io_value =
                0b01010  // ((7.0 - 1.0) / 2.0) => 3 => 0b11
                         // => then reverse apply mask
        },
        AnalogOutputTestParams{
            .test_name = "MaxUint16Value",
            .index = 1,
            .mask = 0xFFFF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .flowstate_value = std::numeric_limits<uint16_t>::max(),
            .expected_raw_io_value = std::numeric_limits<uint16_t>::max(),
        },
        AnalogOutputTestParams{
            .test_name = "NegativeFlowstateValueGetsClampedToZero",
            .index = 1,
            .mask = 0xFFFF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .flowstate_value = -100000.0,
            .expected_raw_io_value = 0,
        },
        AnalogOutputTestParams{
            .test_name = "ValueExceedsUint16",
            .index = 1,
            .mask = 0xFFFF,
            .register_type = IOBlockConfig::DIGITAL_OUTPUT,
            .scaling_factor = 1.0,
            .offset = 0.0,
            .flowstate_value = 100000.0,
            .expected_raw_io_value = std::numeric_limits<
                uint16_t>::max(),  // Should saturate at max uint16_t
        }),
    [](const ::testing::TestParamInfo<
        FanucAnalogOutputADIOManagerTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST_F(StrictProtocolAdioManagerTest, SetOutputsSetsRegisterToZeroIfNoBlocks) {
  ParametrizedSetUp(ADIOBlockSetup::kNoIOBlocks);
  StrictCommandDoublePrecisionPacket command_packet;
  EXPECT_OK(manager_->SetOutputs(command_packet));
  EXPECT_EQ(command_packet.write_io_type, GpioTypeStrictProtocol::kNone);
}

TEST_F(StrictProtocolAdioManagerTest,
       RequestInputsSetsRegisterToZeroIfNoBlocks) {
  ParametrizedSetUp(ADIOBlockSetup::kNoIOBlocks);
  StrictCommandDoublePrecisionPacket command_packet;
  EXPECT_OK(manager_->RequestInputs(command_packet));
  EXPECT_EQ(command_packet.read_io_type, GpioTypeStrictProtocol::kNone);
}

TEST_F(StrictProtocolAdioManagerTest, ReadInputsSetsReturnOkIfNoBlocks) {
  ParametrizedSetUp(ADIOBlockSetup::kNoIOBlocks);
  StrictStatusPacket status_packet;
  EXPECT_OK(
      manager_->ReadInputs(status_packet, /*check_for_stale_data = */ true));
}

struct InputBlock {
  std::string block_name;
  intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType type;
  uint16_t index;
  uint16_t mask;
  std::variant<std::vector<bool>, double> masked_values;
};

struct TestParams {
  std::vector<InputBlock> input_blocks;
};

absl::Status SetInputBlockValues(const InputBlock& input_block,
                                 intrinsic::opcua::OpcuaClient& opcua_client) {
  auto& address_range_mapping = GetAddressRangeMapping();
  auto it = address_range_mapping.find(input_block.type);
  if (it == address_range_mapping.end()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Register type ", input_block.type, " is not supported."));
  }
  const auto& io_source = it->second;

  const auto& offset =
      it->second.start_index +
      fanuc::ToOpcuaIndex(fanuc::FanucIndex(input_block.index)).value();
  std::vector<bool> unmasked_values(kMaxSignalsPerBlock, false);
  size_t masked_index = 0;
  uint16_t masked_int_value = 0;
  if (std::holds_alternative<double>(input_block.masked_values)) {
    // Analog inputs are stored as doubles in the input block. We convert them
    // to 16 bit integers.
    masked_int_value = static_cast<uint16_t>(
        std::clamp(std::get<double>(input_block.masked_values), 0.0,
                   static_cast<double>(std::numeric_limits<uint16_t>::max())));
    const std::bitset<kMaxSignalsPerBlock> masked_bitset(masked_int_value);
    const std::bitset<kMaxSignalsPerBlock> mask_bitset(input_block.mask);
    for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
      if (!mask_bitset.test(i)) {
        continue;
      }

      unmasked_values[i] = masked_bitset.test(masked_index);
      ++masked_index;
    }
  } else {
    INTR_RET_CHECK(
        std::holds_alternative<std::vector<bool>>(input_block.masked_values));
    auto& masked_values =
        std::get<std::vector<bool>>(input_block.masked_values);
    for (size_t i = 0; i < kMaxSignalsPerBlock; ++i) {
      if ((input_block.mask & (1 << i)) == 0) {
        continue;
      }
      unmasked_values[i] = masked_values[masked_index];
      ++masked_index;
    }
  }

  switch (io_source.type) {
    case OpcuaIoSourceType::kDiscreteInputs: {
      intrinsic::opcua::WriteRequest req(kDiscreteInputsNodeId);

      req.SetArrayValue(0, unmasked_values, offset);
      INTR_RET_CHECK_EQ(opcua_client
                            .Write(req, intrinsic::opcua::OpcuaClient::
                                            OnConnectionError::kReturnError)
                            .response.responseHeader.serviceResult,
                        UA_STATUSCODE_GOOD);
    } break;
    case OpcuaIoSourceType::kCoils: {
      intrinsic::opcua::WriteRequest req(kCoilsNodeId);
      req.SetArrayValue(0, unmasked_values, offset);
      INTR_RET_CHECK_EQ(opcua_client
                            .Write(req, intrinsic::opcua::OpcuaClient::
                                            OnConnectionError::kReturnError)
                            .response.responseHeader.serviceResult,
                        UA_STATUSCODE_GOOD);
    } break;
    case OpcuaIoSourceType::kInputRegisters: {
      return absl::InvalidArgumentError(
          "Input registers are not supported by the strict protocol ADIO "
          "manager.");
    } break;
  }
  return absl::OkStatus();
}
absl::StatusOr<intrinsic_proto::icon::FanucConfig> CreateFanucConfig(
    const TestParams& test_params) {
  intrinsic_proto::icon::FanucConfig fanuc_config;
  for (const auto& input_block : test_params.input_blocks) {
    auto& config =
        (*fanuc_config.mutable_input_block_configs())[input_block.block_name];
    config.set_register_type(input_block.type);
    config.set_index(input_block.index);
    config.set_mask(input_block.mask);
    if (std::holds_alternative<double>(input_block.masked_values)) {
      config.mutable_analog_conversion()->set_scaling_factor(1.0);
      config.mutable_analog_conversion()->set_offset(0.0);
    }
  }
  return fanuc_config;
}

class StrictProtocolAdioManagerParametrizedTest
    : public StrictProtocolAdioManagerTest,
      public ::testing::WithParamInterface<TestParams> {};

TEST_P(StrictProtocolAdioManagerParametrizedTest, ReadInputsViaOpcuaWorks) {
  auto port = tsl::net::PickUnusedPortOrDie();
  ASSERT_OK_AND_ASSIGN(auto server, FanucOpcuaServer::Create(port));
  intrinsic::opcua::OpcuaClient opcua_raw_client(
      absl::StrCat("opc.tcp://localhost:", port, "/FANUC/NanoUAServer"),
      intrinsic::opcua::OpcuaClient::Authentication(), absl::Seconds(5));
  ASSERT_OK(opcua_raw_client.Connect());
  // Write the expected IO values to the OPCUA server.
  const TestParams& test_params = GetParam();
  for (const auto& input_block : test_params.input_blocks) {
    ASSERT_OK(SetInputBlockValues(input_block, opcua_raw_client));
  }

  ASSERT_OK_AND_ASSIGN(auto system_variable_mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           /*address_start=*/FanucIndex(1),
                           /*payload_index=*/FanucIndex(1)));
  ASSERT_OK_AND_ASSIGN(
      auto client,
      FanucOpcuaClient::Create(
          "localhost", /*opcua_command_delay=*/absl::Seconds(0.1),
          /*payload_index=*/FanucIndex(1), system_variable_mappings,
          FanucControlBoxVersion::kR30iBPlus, port));

  ASSERT_OK_AND_ASSIGN(auto fanuc_config, CreateFanucConfig(test_params));
  ParametrizedSetUp(fanuc_config);
  manager_->UpdateAllBlockTimestamps(absl::Now());

  auto expect_false_values = [&]() {
    for (const auto& input_block : test_params.input_blocks) {
      if (std::holds_alternative<double>(input_block.masked_values)) {
        ASSERT_OK_AND_ASSIGN(
            auto handle,
            registry_->GetInterfaceHandle<intrinsic_fbs::AIOStatus>(
                input_block.block_name));
        ASSERT_EQ(handle->signals()->size(), 1);
        EXPECT_EQ(handle->signals()->Get(0)->value(), 0.0);
      } else {
        ASSERT_OK_AND_ASSIGN(
            auto handle,
            registry_->GetInterfaceHandle<intrinsic_fbs::DIOStatus>(
                input_block.block_name));
        ASSERT_EQ(handle->signals()->size(),
                  std::bitset<kMaxSignalsPerBlock>(input_block.mask).count());
        for (size_t i = 0; i < handle->signals()->size(); ++i) {
          EXPECT_EQ(handle->signals()->Get(i)->value(), false);
        }
      }
    }
  };

  expect_false_values();
  ASSERT_OK(manager_->UpdateInputsNonRealtime(client));
  expect_false_values();
  EXPECT_OK(manager_->ReadInputsFromOpcuaBuffer());

  // Now, the values should be updated.
  for (const auto& input_block : test_params.input_blocks) {
    if (std::holds_alternative<std::vector<bool>>(input_block.masked_values)) {
      auto& masked_values =
          std::get<std::vector<bool>>(input_block.masked_values);
      ASSERT_OK_AND_ASSIGN(
          auto handle, registry_->GetInterfaceHandle<intrinsic_fbs::DIOStatus>(
                           input_block.block_name));
      ASSERT_EQ(handle->signals()->size(),
                std::bitset<kMaxSignalsPerBlock>(input_block.mask).count());
      for (size_t i = 0; i < handle->signals()->size(); ++i) {
        EXPECT_EQ(handle->signals()->Get(i)->value(), masked_values[i])
            << "i = " << i << " in block " << input_block.block_name;
      }
    } else {
      auto& masked_value = std::get<double>(input_block.masked_values);
      ASSERT_OK_AND_ASSIGN(
          auto handle, registry_->GetInterfaceHandle<intrinsic_fbs::AIOStatus>(
                           input_block.block_name));
      ASSERT_EQ(handle->signals()->size(), 1);
      EXPECT_EQ(handle->signals()->Get(0)->value(), masked_value);
    }
  }
}

INSTANTIATE_TEST_SUITE_P(
    StrictProtocolAdioManagerParametrizedTest,
    StrictProtocolAdioManagerParametrizedTest,
    ::testing::Values(
        TestParams{.input_blocks = {InputBlock{
                       "input", IOBlockConfig::DIGITAL_INPUT, 1, 0b1101,
                       std::vector<bool>({true, false, true})}}},
        TestParams{
            .input_blocks =
                {InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1, 0b1101,
                            std::vector<bool>({true, false, true})},
                 InputBlock{"input_2", IOBlockConfig::DIGITAL_INPUT, 20, 0xF,
                            std::vector<bool>({true, false, false, false, false,
                                               false, false, true})}}},
        TestParams{
            .input_blocks =
                {InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1, 0b1101,
                            std::vector<bool>({true, false, true})},
                 InputBlock{"input_2", IOBlockConfig::DIGITAL_OUTPUT, 4,
                            0b1101, std::vector<bool>({false, true, false})}}},
        TestParams{
            .input_blocks =
                {InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                            0b1101, std::vector<bool>({true, false, true})},
                 InputBlock{
                     "input_2", IOBlockConfig::DIGITAL_INPUT, 4, 0xF,
                     std::vector<bool>({true, false, false, false, false, false,
                                        false, true})}}},
        TestParams{
            .input_blocks =
                {InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                            0b1101, std::vector<bool>({true, false, true})},
                 InputBlock{"input_2", IOBlockConfig::ROBOT_INPUT, 1, 0b11,
                            std::vector<bool>({false, true})},
                 InputBlock{"input_3", IOBlockConfig::DIGITAL_OUTPUT, 1, 0b11,
                            std::vector<bool>({true, false})}}},
        TestParams{.input_blocks =
                       {
                           InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                                      0xFFFF, 1.0},
                       }},
        TestParams{.input_blocks =
                       {
                           InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                                      0xFFFF, 0.0},
                       }},
        TestParams{.input_blocks =
                       {
                           InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                                      0xFFFF, 42.0},
                       }},
        TestParams{.input_blocks =
                       {
                           InputBlock{"input", IOBlockConfig::DIGITAL_INPUT, 1,
                                      0xFFFF, 65535.0},
                       }},
        TestParams{
            .input_blocks = {InputBlock{"input", IOBlockConfig::DIGITAL_INPUT,
                                        1, 0b1101, 5.0},
                             InputBlock{"input_2", IOBlockConfig::DIGITAL_INPUT,
                                        17, 0b1111, 10.0}}}));

TEST_F(StrictProtocolAdioManagerTest, StaleOpcuaDataIsRejected) {
  auto port = tsl::net::PickUnusedPortOrDie();

  ASSERT_OK_AND_ASSIGN(auto server, FanucOpcuaServer::Create(port));
  intrinsic::opcua::OpcuaClient opcua_raw_client(
      absl::StrCat("opc.tcp://localhost:", port, "/FANUC/NanoUAServer"),
      intrinsic::opcua::OpcuaClient::Authentication(), absl::Seconds(5));
  ASSERT_OK(opcua_raw_client.Connect());
  // Write the expected IO values to the OPCUA server.
  {
    // Block 1
    const char* kDiscreteInputsNodeId = "ns=1;i=301";
    intrinsic::opcua::WriteRequest req(kDiscreteInputsNodeId);
    std::vector<bool> values(28000, false);
    auto offset =
        fanuc::ToOpcuaIndex(fanuc::FanucIndex(kInputBlock1Index)).value();
    values[offset + 0] = true;
    values[offset + 1] = true;  // This value is masked out.
    values[offset + 2] = false;
    values[offset + 3] = true;
    req.SetArrayValue(0, values, 0);
    ASSERT_EQ(
        opcua_raw_client
            .Write(
                req,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult,
        UA_STATUSCODE_GOOD);
  }

  ASSERT_OK_AND_ASSIGN(auto system_variable_mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           /*address_start=*/FanucIndex(1),
                           /*payload_index=*/FanucIndex(1)));
  ASSERT_OK_AND_ASSIGN(
      auto client,
      FanucOpcuaClient::Create(
          "localhost", /*opcua_command_delay=*/absl::Seconds(0.1),
          /*payload_index=*/FanucIndex(1), system_variable_mappings,
          FanucControlBoxVersion::kR30iBPlus, port));

  ParametrizedSetUp(ADIOBlockSetup::kDualIOBlocks);
  manager_->UpdateAllBlockTimestamps(absl::Now());

  auto expect_false_values = [&]() {
    {
      // Block 1
      ASSERT_OK_AND_ASSIGN(
          auto handle,
          registry_->GetInterfaceHandle<intrinsic_fbs::DIOStatus>("input"));
      ASSERT_EQ(handle->signals()->size(),
                std::bitset<kMaxSignalsPerBlock>(kInputBlock1Mask).count());
      // Only 3 values are masked. Therefore, the 2nd bit of the value is
      // ignored.
      EXPECT_EQ(handle->signals()->Get(0)->value(), false);
      EXPECT_EQ(handle->signals()->Get(1)->value(), false);
      EXPECT_EQ(handle->signals()->Get(2)->value(), false);
    }
  };

  LOG(INFO) << "Before update";
  expect_false_values();
  ASSERT_OK(manager_->UpdateInputsNonRealtime(client));
  absl::SleepFor(StrictProtocolAdioManager::kMaxNonRealtimeInputBufferAge *
                 1.01);
  LOG(INFO) << "After non-rtupdate";
  expect_false_values();
  EXPECT_THAT(manager_->ReadInputsFromOpcuaBuffer(),
              RealtimeStatusIs(absl::StatusCode::kDeadlineExceeded));
}

TEST(StrictProtocolAdioManagerHelperTest, IsRegisterTypeSupportedWorks) {
  using IOBlockConfig = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  EXPECT_TRUE(StrictProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::DIGITAL_INPUT));
  EXPECT_TRUE(StrictProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::STANDARD_OPERATOR_PANEL_INPUT));
  EXPECT_FALSE(StrictProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::ANALOG_INPUT));
  EXPECT_FALSE(StrictProtocolAdioManager::IsRegisterTypeSupported(
      IOBlockConfig::INVALID));
}

}  // namespace

}  // namespace fanuc
