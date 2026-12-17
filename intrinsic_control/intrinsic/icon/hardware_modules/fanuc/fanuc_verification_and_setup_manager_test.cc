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

#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <sys/types.h>

#include <cstdint>
#include <fstream>
#include <functional>
#include <ios>
#include <iosfwd>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_ftp_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/path_resolver/path_resolver.h"

namespace fanuc {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::Contains;
using ::testing::Each;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::Property;
using ::testing::SizeIs;
using ConfigMode =
    ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig;
using SetupLogMessage = ::intrinsic_proto::icon::SetupLogMessage;

constexpr intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature
    kDisableFtpAccess[] = {ConfigMode::VERIFY_TP_PROGRAM,
                           ConfigMode::WRITE_TP_PROGRAM,
                           ConfigMode::WRITE_IO_MAPPINGS};
constexpr intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature
    kDisableSystemVariables[] = {ConfigMode::SYSTEM_VARIABLES};
constexpr absl::Duration kOpcuaCommandDelay = absl::Milliseconds(10);
constexpr absl::Duration kCycleDuration = absl::Milliseconds(4);
constexpr absl::string_view kDefaultRobotModel = "";
constexpr absl::string_view kFtpAddress = "127.0.0.1";
constexpr absl::string_view kFtpUsername = "";
constexpr absl::string_view kFtpPassword = "";
constexpr FanucIndex kProgramIndex = FanucIndex(1);
constexpr FanucIndex kPayloadIndex = FanucIndex(1);
constexpr absl::string_view kRemoteIoMappingFilepath = "MD:\\DIOCFGSV.IO";
constexpr absl::string_view kBackupIoMappingDirectory = "FR:\\flowstate\\";
constexpr absl::string_view kBackupIoMappingFilepath =
    "FR:\\flowstate\\DIOCFGSV_IO.bak";

std::string GetIoMappingsFile() {
  return intrinsic::PathResolver::ResolveRunfilesPathForTest(
      "intrinsic_control/intrinsic/icon/hardware_modules/fanuc/data/"
      "DIOCFGSV.IO");
}

absl::StatusOr<std::vector<uint8_t>> ReadIoMappingFiles() {
  std::ifstream file(GetIoMappingsFile().data(),
                     std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Could not open file: ", GetIoMappingsFile()));
  }
  std::streampos size = file.tellg();
  std::vector<uint8_t> expected_io_mappings(size);
  file.seekg(0, std::ios::beg);
  file.read(reinterpret_cast<char*>(expected_io_mappings.data()), size);
  if (expected_io_mappings.empty()) {
    return absl::InvalidArgumentError(
        absl::StrCat("IO mappings file is empty: ", GetIoMappingsFile()));
  }
  return expected_io_mappings;
}

class FanucVerificationAndSetupManagerTestBase : public ::testing::Test {
 protected:
  static FanucVersion GetFanucVersion(
      const FanucControlBoxVersion control_box_version) {
    if (control_box_version == FanucControlBoxVersion::kR30iBPlus) {
      return {"7DF5/53", FanucControlBoxVersion::kR30iBPlus, 53};
    }
    return {"7DH1/30", FanucControlBoxVersion::kR50iA, 30};
  }

  virtual FanucVersion GetVersion() const = 0;

  std::vector<ConfigurationValue> GetConfigurationValues(
      absl::string_view robot_model) const {
    if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
      return FanucR30iBPlusConfigurationValues(robot_model,
                                               kDefaultFilterLength);
    } else if (GetVersion().type == FanucControlBoxVersion::kR50iA) {
      return FanucR50iAConfigurationValues(robot_model, kDefaultFilterLength);
    } else {
      CHECK(false) << "Unknown FANUC version: " << GetVersion().raw_version;
    }
  }

  void SetUp() override {
    port_ = tsl::net::PickUnusedPortOrDie();
    ASSERT_OK_AND_ASSIGN(opcua_server_, FanucOpcuaServer::Create(port_));

    SystemVariableMappings system_variable_mappings;
    if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
      ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                           SystemVariableMappings::CreateForR30iBPlus(
                               /*address_start=*/FanucIndex(1),
                               /*payload_index=*/FanucIndex(1)));
    } else if (GetVersion().type == FanucControlBoxVersion::kR50iA) {
      ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                           SystemVariableMappings::CreateForR50iA(
                               /*address_start=*/FanucIndex(1),
                               /*payload_index=*/FanucIndex(1)));
    } else {
      FAIL() << "Unknown FANUC version: " << GetVersion().raw_version;
    }
    config_values_ = GetConfigurationValues(kDefaultRobotModel);

    ASSERT_OK(FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
        system_variable_mappings, config_values_));
    ASSERT_OK_AND_ASSIGN(
        auto client, FanucOpcuaClient::Create("localhost", kOpcuaCommandDelay,
                                              /*payload_index=*/FanucIndex(1),
                                              system_variable_mappings,
                                              GetVersion().type, port_));
    client_ = std::make_unique<FanucOpcuaClient>(std::move(client));
    auto remainingFtpPortAttempts = 10;
    auto status = absl::OkStatus();
    while (remainingFtpPortAttempts > 0) {
      int ftp_port = tsl::net::PickUnusedPortOrDie();
      fake_ftp_server_ = std::make_unique<FakeFtpServer>(
          kFtpAddress, ftp_port, kFtpUsername, kFtpPassword,
          /*connection_name=*/"test_ftp");
      ASSERT_OK(fake_ftp_server_->SetBinaryFile(
          kRemoteIoMappingFilepath, std::vector<uint8_t>(10000, 0)));
      if (status = fake_ftp_server_->Start(); status.ok()) {
        ftp_port_ = ftp_port;
        return;
      }
      remainingFtpPortAttempts--;
    }

    FAIL() << "Failed to start fake FTP server: " << status;
  }

 protected:
  uint16_t port_;
  uint16_t ftp_port_;
  std::unique_ptr<FanucOpcuaServer> opcua_server_;
  std::unique_ptr<FanucOpcuaClient> client_;
  std::unique_ptr<FakeFtpServer> fake_ftp_server_;
  std::vector<ConfigurationValue> config_values_;
};

class FanucVerificationAndSetupManagerTest
    : public FanucVerificationAndSetupManagerTestBase,
      public ::testing::WithParamInterface<FanucControlBoxVersion> {
 protected:
  FanucVersion GetVersion() const override {
    return GetFanucVersion(GetParam());
  }
};

INSTANTIATE_TEST_SUITE_P(FanucVerificationAndSetupManagerTests,
                         FanucVerificationAndSetupManagerTest,
                         ::testing::Values(FanucControlBoxVersion::kR30iBPlus,
                                           FanucControlBoxVersion::kR50iA));

TEST_P(FanucVerificationAndSetupManagerTest, FixtureOk) {}

TEST_P(FanucVerificationAndSetupManagerTest, SetupAndVerifyAgree) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(auto setup_log_report, manager.Setup({}));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(auto verify_log_report, manager.Verify({}));
  EXPECT_FALSE(verify_log_report.HasErrors());
}

TEST_P(FanucVerificationAndSetupManagerTest, WrongRobotModel) {
  SystemVariableMappings system_variable_mappings;
  if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR30iBPlus(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  } else if (GetVersion().type == FanucControlBoxVersion::kR50iA) {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR50iA(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  } else {
    FAIL() << "Unsupported FANUC version: "
           << static_cast<int>(GetVersion().type);
  }

  const std::vector<ConfigurationValue> config_values =
      GetConfigurationValues("SmallRobot");

  ASSERT_OK(FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
      system_variable_mappings, config_values));
  ASSERT_OK_AND_ASSIGN(auto client,
                       FanucOpcuaClient::Create("localhost", kOpcuaCommandDelay,
                                                /*payload_index=*/FanucIndex(1),
                                                system_variable_mappings,
                                                GetVersion().type, port_));

  const std::vector<ConfigurationValue> big_robot_config_values =
      GetConfigurationValues("BigRobot");

  FanucVerificationAndSetupManager manager(
      GetVersion(), client, kFtpAddress, ftp_port_, kFtpUsername, kFtpPassword,
      kProgramIndex, kPayloadIndex, kCycleDuration, big_robot_config_values);
  ASSERT_OK_AND_ASSIGN(auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK(MappingAccessor(client).WriteString(kRobotModel, "SmallRobot"));
  ASSERT_OK_AND_ASSIGN(auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_TRUE(verify_log_report.HasErrors());

  const std::string expected_robot_model_var =
      GetVersion().type == FanucControlBoxVersion::kR30iBPlus
          ? "$SCR_GRP[1].$robot_model"
          : "$MOTION_GROUP_CONFIG.ROBOT_ID[1]";
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr(expected_robot_model_var)))));
}

struct CustomConfigValueTestParams {
  std::string config_variable_name;
  SystemVariableValue config_value;
  std::function<void(FanucOpcuaClient&)> check_value_func;
};

class FanucVerificationAndSetupManagerCustomConfigTest
    : public FanucVerificationAndSetupManagerTestBase,
      public ::testing::WithParamInterface<
          std::tuple<FanucControlBoxVersion, CustomConfigValueTestParams>> {
 protected:
  FanucVersion GetVersion() const override {
    return GetFanucVersion(std::get<0>(GetParam()));
  }
};

TEST_P(FanucVerificationAndSetupManagerCustomConfigTest, CustomConfigValue) {
  const CustomConfigValueTestParams& params = std::get<1>(GetParam());
  SystemVariableMappings system_variable_mappings;
  if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR30iBPlus(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  } else {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR50iA(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  }

  std::vector<ConfigurationValue> config_values =
      GetConfigurationValues(kDefaultRobotModel);

  config_values.push_back(ConfigurationValue{
      .name = params.config_variable_name,
      .variable_name = params.config_variable_name,
      .desired_value = params.config_value,
      .mode = ConfigurationValue::Mode::kSetup,
  });
  ASSERT_OK(FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
      system_variable_mappings, config_values));
  ASSERT_OK_AND_ASSIGN(auto client,
                       FanucOpcuaClient::Create("localhost", kOpcuaCommandDelay,
                                                /*payload_index=*/FanucIndex(1),
                                                system_variable_mappings,
                                                GetVersion().type, port_));
  FanucVerificationAndSetupManager manager(
      GetVersion(), client, kFtpAddress, ftp_port_, kFtpUsername, kFtpPassword,
      kProgramIndex, kPayloadIndex, kCycleDuration, config_values);
  ASSERT_OK_AND_ASSIGN(auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(verify_log_report.HasErrors());
  params.check_value_func(client);
}

INSTANTIATE_TEST_SUITE_P(
    FanucVerificationAndSetupManagerCustomConfigTests,
    FanucVerificationAndSetupManagerCustomConfigTest,
    ::testing::Combine(
        ::testing::Values(FanucControlBoxVersion::kR30iBPlus,
                          FanucControlBoxVersion::kR50iA),
        ::testing::ValuesIn<CustomConfigValueTestParams>({
            {
                "int16_test",
                int16_t{-42},
                [](FanucOpcuaClient& client) {
                  EXPECT_THAT(
                      MappingAccessor(client).Get16BitInteger("int16_test"),
                      IsOkAndHolds(-42));
                },
            },
            {
                "int32_test",
                -1,
                [](FanucOpcuaClient& client) {
                  EXPECT_THAT(
                      MappingAccessor(client).Get32BitInteger("int32_test"),
                      IsOkAndHolds(-1));
                },
            },
            {
                "float_test",
                1.337f,
                [](FanucOpcuaClient& client) {
                  EXPECT_THAT(
                      MappingAccessor(client).Get32BitFloat("float_test"),
                      IsOkAndHolds(1.337f));
                },
            },
            {
                "string_test",
                "test_string",
                [](FanucOpcuaClient& client) {
                  EXPECT_THAT(MappingAccessor(client).GetString("string_test"),
                              IsOkAndHolds("test_string"));
                },
            },
        })),
    [](const ::testing::TestParamInfo<
        FanucVerificationAndSetupManagerCustomConfigTest::ParamType>& info) {
      const std::string version_str =
          std::get<0>(info.param) == FanucControlBoxVersion::kR30iBPlus
              ? "R30iBPlus"
              : "R50iA";
      return absl::StrCat(
          version_str, "_",
          absl::StrReplaceAll(
              std::get<1>(info.param).config_variable_name,
              {{"$", "_"}, {".", "_"}, {"[", "_"}, {"]", "_"}, {" ", "_"}}));
    });

struct ConfigValueTestParams {
  std::string config_variable_name;
  std::function<absl::Status(MappingAccessor&, uint16_t)> write_value_func;
};

class FanucVerificationAndSetupManagerConfigTest
    : public FanucVerificationAndSetupManagerTestBase,
      public ::testing::WithParamInterface<
          std::tuple<FanucControlBoxVersion, ConfigValueTestParams>> {
 protected:
  FanucVersion GetVersion() const override {
    return GetFanucVersion(std::get<0>(GetParam()));
  }
};

TEST_P(FanucVerificationAndSetupManagerConfigTest, WrongConfigValue) {
  const ConfigValueTestParams& params = std::get<1>(GetParam());

  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, tsl::net::PickUnusedPortOrDie(),
      kFtpUsername, kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_);
  ASSERT_OK_AND_ASSIGN(auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());

  const auto it = std::find_if(config_values_.begin(), config_values_.end(),
                               [&](const ConfigurationValue& val) {
                                 return val.name == params.config_variable_name;
                               });
  ASSERT_NE(it, config_values_.end());
  if (!it->variable_name.has_value()) {
    return;
  }

  MappingAccessor accessor(*client_);
  ASSERT_OK(params.write_value_func(accessor, 1));
  ASSERT_OK_AND_ASSIGN(auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr(params.config_variable_name)))));
}

INSTANTIATE_TEST_SUITE_P(
    FanucVerificationAndSetupManagerConfigTests,
    FanucVerificationAndSetupManagerConfigTest,
    ::testing::Combine(
        ::testing::Values(FanucControlBoxVersion::kR30iBPlus,
                          FanucControlBoxVersion::kR50iA),
        ::testing::ValuesIn<ConfigValueTestParams>({
            {
                kStreamMotionNetworkPort,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionNetworkPort,
                                                    1);
                },
            },
            {
                kStreamMotionTaskPriority,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionTaskPriority,
                                                    1);
                },
            },
            {
                kStreamMotionTaskPriority2,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionTaskPriority2,
                                                    1);
                },
            },
            {
                kStreamMotionPacketStack,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionPacketStack,
                                                    1);
                },
            },
            {
                kStreamMotionLimitMode,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionLimitMode, 1);
                },
            },
            {
                kStreamMotionFilterLength,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionFilterLength,
                                                    1);
                },
            },
            {
                kStreamMotionStartMove,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kStreamMotionStartMove, 1);
                },
            },
            {
                kShellCfgUseAbort,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kShellCfgUseAbort, 0);
                },
            },
            {
                kShellCfgCstopiAll,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kShellCfgCstopiAll, 0);
                },
            },
            {
                kOpworkUopDisable,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kOpworkUopDisable, 2);
                },
            },
            {
                kRemoteCfgRemoteType,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kRemoteCfgRemoteType, 0);
                },
            },
            {
                kIoAutoCfg,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kIoAutoCfg, 1);
                },
            },
            {
                kIoAutoUop,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kIoAutoUop, 1);
                },
            },
            {
                kProgramSelectionMode,
                [](MappingAccessor& accessor, uint16_t value) {
                  return accessor.Write16BitInteger(kProgramSelectionMode, 0);
                },
            },
        })),
    [](const ::testing::TestParamInfo<
        FanucVerificationAndSetupManagerConfigTest::ParamType>& info) {
      const std::string version_str =
          std::get<0>(info.param) == FanucControlBoxVersion::kR30iBPlus
              ? "R30iBPlus"
              : "R50iA";
      return absl::StrCat(
          version_str, "_",
          absl::StrReplaceAll(
              std::get<1>(info.param).config_variable_name,
              {{"$", "_"}, {".", "_"}, {"[", "_"}, {"]", "_"}, {" ", "_"}}));
    });

TEST_P(FanucVerificationAndSetupManagerTest,
       WrongCycleDurationIgnoredWhenVerificationFeatureDisabled) {
  constexpr intrinsic_proto::icon::
      FanucConfig_VerificationAndSetupConfig_Feature disabled_features[] = {
          ConfigMode::SYSTEM_VARIABLES, ConfigMode::VERIFY_TP_PROGRAM,
          ConfigMode::WRITE_TP_PROGRAM, ConfigMode::WRITE_IO_MAPPINGS};
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_);
  ASSERT_OK_AND_ASSIGN(auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(disabled_features)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK(MappingAccessor(*client_).Write16BitInteger(
      kCycleDurationMappingName,
      absl::ToInt64Milliseconds(kCycleDuration) * 2));
  ASSERT_OK_AND_ASSIGN(auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(disabled_features)));
  EXPECT_FALSE(verify_log_report.HasErrors());
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramOk) {
  ASSERT_OK_AND_ASSIGN(
      std::string program,
      FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
          "test_program", 1, 5));
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_FALSE(log_report.HasErrors());
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramNoOverride) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  PAYLOAD[1] ;
   2:  IBGN start[5] ;
   3:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("OVERRIDE=100%")))));
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramNoPayload) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  IBGN start[5] ;
   3:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(
          AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                Property(&SetupLogMessage::message, HasSubstr("PAYLOAD[X]")))));
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramNoIBGNStart) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[1] ;
   3:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("IBGN start[X]")))));
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramNoIBGNEnd) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[1] ;
   3:  IBGN start[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("IBGN end[X]")))));
}

TEST(FanucVerificationAndSetupManager,
     VerifyTeachPendantProgramOverrideAfterIBGNStart) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  PAYLOAD[1] ;
   2:  IBGN start[5] ;
   3:  OVERRIDE=100% ;
   4:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(
          AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                Property(&SetupLogMessage::message,
                         HasSubstr("OVERRIDE=100% must appear before IBGN")))));
}

TEST(FanucVerificationAndSetupManager,
     VerifyTeachPendantProgramPayloadAfterIBGNStart) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  IBGN start[5] ;
   3:  IBGN end[5] ;
   4:  PAYLOAD[1] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message,
                   HasSubstr("PAYLOAD command must appear before IBGN")))));
}

TEST(FanucVerificationAndSetupManager,
     VerifyTeachPendantProgramIBGNStartAfterIBGNEnd) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[1] ;
   3:  IBGN end[5] ;
   4:  IBGN start[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message,
                   HasSubstr("IBGN start must appear before IBGN end")))));
}

TEST(FanucVerificationAndSetupManager, VerifyTeachPendantProgramMotionCommand) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[1] ;
   3:  IBGN start[5] ;
   4:  J P[1] ;
   5:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Each(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("motion commands")))));
}

TEST(FanucVerificationAndSetupManager,
     VerifyTeachPendantProgramIgnoreComments) {
  std::string program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  PAYLOAD[1] ;
   2:  // OVERRIDE=100% ;
   3:  IBGN start[5] ;
   4:  IBGN end[5] ;
/POS
/END
)";
  const auto log_report =
      FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program);
  EXPECT_THAT(
      absl::StrJoin(
          FanucVerificationAndSetupManager::VerifyTeachPendantProgram(program)
              .GetErrorMessages(),
          "\n"),
      HasSubstr("OVERRIDE=100%"));
}

TEST(FanucVerificationAndSetupManager, GenerateFlowstateTeachPendantProgramOk) {
  std::string expected_program = R"(/PROG  test_program
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[1] ;
   3:  IBGN start[5] ;
   4:  IBGN end[5] ;
/POS
/END
)";
  EXPECT_THAT(
      FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
          "test_program", 1, 5),
      IsOkAndHolds(Eq(expected_program)));
}

TEST(FanucVerificationAndSetupManager,
     GenerateFlowstateTeachPendantProgramEmptyProgramName) {
  EXPECT_THAT(
      FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
          /*program_name=*/"", /*payload_index=*/1, /*stream_motion_index=*/5),
      StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr("Program name")));
}

TEST(FanucVerificationAndSetupManager,
     GenerateFlowstateTeachPendantProgramInvalidPayloadIndex) {
  EXPECT_THAT(
      FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
          /*program_name=*/"test_program", /*payload_index=*/0,
          /*stream_motion_index=*/5),
      StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr("Payload index")));
}

TEST(FanucVerificationAndSetupManager,
     GenerateFlowstateTeachPendantProgramInvalidStreamMotionIndex) {
  EXPECT_THAT(
      FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
          /*program_name=*/"test_program", /*payload_index=*/1,
          /*stream_motion_index=*/0),
      StatusIs(absl::StatusCode::kInvalidArgument,
               HasSubstr("Stream motion index")));
}

TEST_P(FanucVerificationAndSetupManagerTest, NoTeachPendantProgram) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(
      auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_FALSE(setup_log_report.HasErrors());

  // Delete the teach pendant program file.
  ASSERT_OK(fake_ftp_server_->DeleteFile("MD:\\PNS0001.LS"));

  ASSERT_OK_AND_ASSIGN(
      auto verify_log_report,
      manager.Verify(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(
      verify_log_report.GetLogMessages(),
      Contains(
          AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                Property(&SetupLogMessage::message, HasSubstr("not found")))));
}

struct ProgramTestParams {
  std::string program_content;
  std::string expected_error_message;
};

class FanucVerificationAndSetupManagerProgramTest
    : public FanucVerificationAndSetupManagerTestBase,
      public ::testing::WithParamInterface<
          std::tuple<FanucControlBoxVersion, ProgramTestParams>> {
 protected:
  FanucVersion GetVersion() const override {
    return GetFanucVersion(std::get<0>(GetParam()));
  }
};

TEST_P(FanucVerificationAndSetupManagerProgramTest, TeachPendantProgramError) {
  const ProgramTestParams& params = std::get<1>(GetParam());

  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(auto setup_log_report, manager.Setup({}));
  EXPECT_FALSE(setup_log_report.HasErrors());

  ASSERT_OK(fake_ftp_server_->SetAsciiFile("MD:\\PNS0001.LS",
                                           params.program_content));

  ASSERT_OK_AND_ASSIGN(auto verify_log_report, manager.Verify({}));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr(params.expected_error_message)))));
}

INSTANTIATE_TEST_SUITE_P(
    FanucVerificationAndSetupManagerProgramTests,
    FanucVerificationAndSetupManagerProgramTest,
    ::testing::Combine(
        ::testing::Values(FanucControlBoxVersion::kR30iBPlus,
                          FanucControlBoxVersion::kR50iA),
        ::testing::ValuesIn<ProgramTestParams>({
            {/*program_content=*/"",
             /*expected_error_message=*/"Program is empty"},
            {/*program_content=*/"/PROG  0001",
             /*expected_error_message=*/"Program does not contain '/MN'"},
            // We do not repeat all the program check errors here, as they are
            // already tested in `VerifyTeachPendantProgram*` tests above.
        })),
    [](const ::testing::TestParamInfo<
        FanucVerificationAndSetupManagerProgramTest::ParamType>& info) {
      const std::string version_str =
          std::get<0>(info.param) == FanucControlBoxVersion::kR30iBPlus
              ? "R30iBPlus"
              : "R50iA";
      return absl::StrCat(
          version_str, "_",
          absl::StrReplaceAll(std::get<1>(info.param).expected_error_message,
                              {{" ", "_"}, {"'", "_"}, {"/", "_"}}));
    });

TEST_P(FanucVerificationAndSetupManagerTest,
       TeachPendantProgramAlreadyExistsAsDirectory) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK(fake_ftp_server_->MakeDirectory("MD:\\PNS0001.LS"));
  ASSERT_OK_AND_ASSIGN(
      const auto log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("already exists as directory")))));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       TeachPendantProgramAlreadyExistsWithButNotAValidProgram) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK(fake_ftp_server_->SetAsciiFile("MD:\\PNS0001.LS", "/PROG  0001"));

  ASSERT_OK_AND_ASSIGN(
      const auto log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_TRUE(log_report.HasErrors());
  EXPECT_THAT(
      log_report.GetLogMessages(),
      Contains(AllOf(
          Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
          Property(&SetupLogMessage::message, HasSubstr("delete/rename")))));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       IoMappingsGetsCreatedIfItDoesNotExist) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(
      auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_THAT(
      setup_log_report.GetLogMessages(),
      Each(Property(&SetupLogMessage::severity, SetupLogMessage::INFO)));
  EXPECT_TRUE(fake_ftp_server_->FileExists(kRemoteIoMappingFilepath));

  ASSERT_OK_AND_ASSIGN(auto expected_io_mappings, ReadIoMappingFiles());
  EXPECT_THAT(fake_ftp_server_->GetFile(kRemoteIoMappingFilepath),
              IsOkAndHolds(SizeIs(expected_io_mappings.size())));
  EXPECT_THAT(fake_ftp_server_->GetFile(kRemoteIoMappingFilepath),
              IsOkAndHolds(Eq(expected_io_mappings)));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       IoMappingsGetsOverwrittenIfItAlreadyExist) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(kRemoteIoMappingFilepath,
                                            std::vector<uint8_t>(100, 0)));
  ASSERT_OK_AND_ASSIGN(
      auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  EXPECT_TRUE(fake_ftp_server_->FileExists(kRemoteIoMappingFilepath));

  ASSERT_OK_AND_ASSIGN(auto expected_io_mappings, ReadIoMappingFiles());
  EXPECT_THAT(fake_ftp_server_->GetFile(kRemoteIoMappingFilepath),
              IsOkAndHolds(SizeIs(expected_io_mappings.size())));
  EXPECT_THAT(fake_ftp_server_->GetFile(kRemoteIoMappingFilepath),
              IsOkAndHolds(Eq(expected_io_mappings)));
}

TEST_P(FanucVerificationAndSetupManagerTest, IoMappingsBackupGetsCreated) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  std::vector<uint8_t> io_mappings(100, 123);
  ASSERT_OK(
      fake_ftp_server_->SetBinaryFile(kRemoteIoMappingFilepath, io_mappings));
  ASSERT_OK_AND_ASSIGN(
      const auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  EXPECT_TRUE(fake_ftp_server_->FileExists(kBackupIoMappingFilepath));
  EXPECT_THAT(fake_ftp_server_->GetFile(kBackupIoMappingFilepath),
              IsOkAndHolds(Eq(io_mappings)));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       IoMappingsBackupDirectoryGetsCreated) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(kRemoteIoMappingFilepath,
                                            std::vector<uint8_t>(100, 0)));
  ASSERT_OK_AND_ASSIGN(
      const auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  EXPECT_TRUE(fake_ftp_server_->FileExists(kBackupIoMappingDirectory));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       IoMappingsBackupFileAlreadyExists) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(kBackupIoMappingFilepath,
                                            std::vector<uint8_t>(100, 0)));
  for (int i = 1; i <= 10; ++i) {
    ASSERT_OK(fake_ftp_server_->SetBinaryFile(
        absl::StrCat(kBackupIoMappingDirectory, "DIOCFGSV_IO_", i, ".bak"),
        std::vector<uint8_t>(100, 0)));
  }
  ASSERT_OK_AND_ASSIGN(
      const auto setup_log_report,
      manager.Setup(absl::MakeConstSpan(kDisableSystemVariables)));
  EXPECT_TRUE(setup_log_report.HasErrors());
  EXPECT_THAT(setup_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("unique backup file name")))));
}

TEST(FanucVerificationAndSetupManager, GetMinimumPatchVersionDefault) {
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "LR Mate 200iD"),
            53);
  EXPECT_EQ(
      GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus, "CRX-10iA/L"),
      90);
  EXPECT_EQ(
      GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus, "crx-10ia/l"),
      90);
  EXPECT_EQ(
      GetMinimumPatchVersion(FanucControlBoxVersion::kR50iA, "LR Mate 200iD"),
      30);
  EXPECT_EQ(
      GetMinimumPatchVersion(FanucControlBoxVersion::kUnknown, "AnyRobot"), 0);
}

TEST(FanucVerificationAndSetupManager, GetMinimumPatchVersionWithOverrides) {
  constexpr RobotModelVersionOverride overrides[] = {
      {FanucControlBoxVersion::kR30iBPlus, "CRX-10", 60},
      {FanucControlBoxVersion::kR30iBPlus, "CRX", 55},
      {FanucControlBoxVersion::kR30iBPlus, "CR-[0-9]+", 70},
      {FanucControlBoxVersion::kR50iA, "CRX", 35},
      {FanucControlBoxVersion::kR30iBPlus, "M-10", 58},
  };
  // Matches "CRX-10" first on R30iB+.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "CRX-10iA/L", overrides),
            60);
  // Matches "CRX" on R30iB+ when not CRX-10.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "CRX-20iA/L", overrides),
            55);
  // Matches regex pattern "CR-[0-9]+" on R30iB+ for CR series (not matching
  // CRX).
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "CR-35iA", overrides),
            70);
  // Matches "CRX" on R50iA.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR50iA, "CRX-10iA/L",
                                   overrides),
            35);
  // Matches "M-10" on R30iB+.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "M-10iD/12", overrides),
            58);
  // Controller type mismatch: "M-10" override is only for R30iB+, so R50iA gets
  // default.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR50iA, "M-10iD/12",
                                   overrides),
            30);
  // No match falls back to default.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "LR Mate 200iD", overrides),
            53);
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR50iA,
                                   "LR Mate 200iD", overrides),
            30);
  // Case-insensitive regex match.
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "crx-10ia/l", overrides),
            60);
  EXPECT_EQ(GetMinimumPatchVersion(FanucControlBoxVersion::kR30iBPlus,
                                   "m-10id/12", overrides),
            58);
}

TEST_P(FanucVerificationAndSetupManagerTest, VersionCheckOk) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(const auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::INFO),
                  Property(&SetupLogMessage::message,
                           HasSubstr(GetVersion().raw_version)))));
}

TEST_P(FanucVerificationAndSetupManagerTest, VersionCheckOutdated) {
  const FanucVersion outdated_version =
      GetVersion().type == FanucControlBoxVersion::kR30iBPlus
          ? FanucVersion{"7DF5/50", FanucControlBoxVersion::kR30iBPlus, 50}
          : FanucVersion{"7DH1/20", FanucControlBoxVersion::kR50iA, 20};

  FanucVerificationAndSetupManager manager(
      outdated_version, *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(const auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("minimum required version")))));
}

TEST_P(FanucVerificationAndSetupManagerTest, VersionCheckUnknownVersion) {
  const FanucVersion unknown_version{"UNKNOWN",
                                     FanucControlBoxVersion::kUnknown, 0};

  FanucVerificationAndSetupManager manager(
      unknown_version, *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  constexpr ConfigMode::Feature kDisabledFeatures[] = {
      ConfigMode::SYSTEM_VARIABLES, ConfigMode::VERIFY_TP_PROGRAM,
      ConfigMode::WRITE_TP_PROGRAM, ConfigMode::WRITE_IO_MAPPINGS};
  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisabledFeatures)));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("unknown or unsupported")))));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       VersionCheckIgnoredWhenFeatureDisabled) {
  const FanucVersion outdated_version =
      GetVersion().type == FanucControlBoxVersion::kR30iBPlus
          ? FanucVersion{"7DF5/50", FanucControlBoxVersion::kR30iBPlus, 50}
          : FanucVersion{"7DH1/20", FanucControlBoxVersion::kR50iA, 20};

  FanucVerificationAndSetupManager manager(
      outdated_version, *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  constexpr ConfigMode::Feature kDisabledFeatures[] = {
      ConfigMode::VERIFY_TP_PROGRAM, ConfigMode::WRITE_TP_PROGRAM,
      ConfigMode::WRITE_IO_MAPPINGS,
      ConfigMode::VERIFY_CONTROLLER_SOFTWARE_VERSION};
  ASSERT_OK_AND_ASSIGN(const auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisabledFeatures)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisabledFeatures)));
  EXPECT_FALSE(verify_log_report.HasErrors());
}

TEST_P(FanucVerificationAndSetupManagerTest,
       VersionCheckFailsWhenRobotModelNotMapped) {
  SystemVariableMappings system_variable_mappings;
  if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR30iBPlus(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  } else if (GetVersion().type == FanucControlBoxVersion::kR50iA) {
    ASSERT_OK_AND_ASSIGN(system_variable_mappings,
                         SystemVariableMappings::CreateForR50iA(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
  } else {
    FAIL() << "Unsupported FANUC version: "
           << static_cast<int>(GetVersion().type);
  }
  ASSERT_OK_AND_ASSIGN(auto client,
                       FanucOpcuaClient::Create("localhost", kOpcuaCommandDelay,
                                                /*payload_index=*/FanucIndex(1),
                                                system_variable_mappings,
                                                GetVersion().type, port_));

  FanucVerificationAndSetupManager manager(
      GetVersion(), client, kFtpAddress, ftp_port_, kFtpUsername, kFtpPassword,
      kProgramIndex, kPayloadIndex, kCycleDuration,
      /*config_values=*/{}, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(const auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_TRUE(verify_log_report.HasErrors());
  EXPECT_THAT(verify_log_report.GetLogMessages(),
              Contains(AllOf(
                  Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("Failed to fetch robot model")))));
}

TEST_P(FanucVerificationAndSetupManagerTest,
       VersionCheckModelSpecificMinPatch) {
  FanucVerificationAndSetupManager manager(
      GetVersion(), *client_, kFtpAddress, ftp_port_, kFtpUsername,
      kFtpPassword, kProgramIndex, kPayloadIndex, kCycleDuration,
      config_values_, GetIoMappingsFile());
  ASSERT_OK_AND_ASSIGN(const auto setup_log_report,
                       manager.Setup(absl::MakeConstSpan(kDisableFtpAccess)));
  EXPECT_FALSE(setup_log_report.HasErrors());
  ASSERT_OK(MappingAccessor(*client_).WriteString(kRobotModel, "CRX-10iA/L"));

  ASSERT_OK_AND_ASSIGN(const auto verify_log_report,
                       manager.Verify(absl::MakeConstSpan(kDisableFtpAccess)));
  if (GetVersion().type == FanucControlBoxVersion::kR30iBPlus) {
    EXPECT_TRUE(verify_log_report.HasErrors());
    EXPECT_THAT(
        verify_log_report.GetLogMessages(),
        Contains(
            AllOf(Property(&SetupLogMessage::severity, SetupLogMessage::ERROR),
                  Property(&SetupLogMessage::message,
                           HasSubstr("minimum required version for robot "
                                     "'CRX-10iA/L' is patch 90")))));
  } else {
    EXPECT_FALSE(verify_log_report.HasErrors());
  }
}

TEST(FanucVerificationAndSetupManager, GetMatchingDisallowedVersionRule) {
  const std::vector<DisallowedRobotModelVersionRule> denylist = {
      {.control_box_version = FanucControlBoxVersion::kR30iBPlus,
       .robot_model_pattern = "CRX",
       .min_disallowed_patch = 54,
       .max_disallowed_patch = 56,
       .reason = "Known bug in patch 54-56"},
      {.control_box_version = FanucControlBoxVersion::kR30iBPlus,
       .robot_model_pattern = "CR-[0-9]+",
       .min_disallowed_patch = 60,
       .max_disallowed_patch = 62,
       .reason = "Known bug for CR series"},
      {.control_box_version = FanucControlBoxVersion::kR50iA,
       .robot_model_pattern = "M-10",
       .min_disallowed_patch = 32,
       .max_disallowed_patch = 32,
       .reason = "Known issue with patch 32"},
  };

  // Matches in range [54, 56] for CRX on R30iB+.
  const auto match1 = GetMatchingDisallowedVersionRule(
      FanucControlBoxVersion::kR30iBPlus, "CRX-10iA/L", 55, denylist);
  ASSERT_TRUE(match1.has_value());
  EXPECT_EQ(match1->robot_model_pattern, "CRX");
  EXPECT_EQ(match1->reason, "Known bug in patch 54-56");

  // Regex pattern "CR-[0-9]+" matches CR-35iA but not CRX-10iA/L.
  const auto match_cr = GetMatchingDisallowedVersionRule(
      FanucControlBoxVersion::kR30iBPlus, "CR-35iA", 61, denylist);
  ASSERT_TRUE(match_cr.has_value());
  EXPECT_EQ(match_cr->robot_model_pattern, "CR-[0-9]+");
  EXPECT_FALSE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "CRX-10iA/L", 61, denylist)
          .has_value());

  // Exact bounds check [54, 56].
  EXPECT_TRUE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "CRX-10iA/L", 54, denylist)
          .has_value());
  EXPECT_TRUE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "CRX-10iA/L", 56, denylist)
          .has_value());

  // Outside range (patch 57).
  EXPECT_FALSE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "CRX-10iA/L", 57, denylist)
          .has_value());

  // Single patch match (patch 32 on R50iA for M-10).
  const auto match2 = GetMatchingDisallowedVersionRule(
      FanucControlBoxVersion::kR50iA, "M-10iD/12", 32, denylist);
  ASSERT_TRUE(match2.has_value());
  EXPECT_EQ(match2->reason, "Known issue with patch 32");

  // Controller type mismatch.
  EXPECT_FALSE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "M-10iD/12", 32, denylist)
          .has_value());

  // Pattern mismatch.
  EXPECT_FALSE(GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR50iA,
                                                "LR Mate 200iD", 32, denylist)
                   .has_value());

  // Case-insensitive pattern match.
  EXPECT_TRUE(
      GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR30iBPlus,
                                       "crx-10ia/l", 55, denylist)
          .has_value());
  EXPECT_TRUE(GetMatchingDisallowedVersionRule(FanucControlBoxVersion::kR50iA,
                                               "m-10id/12", 32, denylist)
                  .has_value());
}

}  // namespace
}  // namespace fanuc
