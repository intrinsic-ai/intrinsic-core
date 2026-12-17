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

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/strings/substitute.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_ftp_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/log_report.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "re2/re2.h"

namespace fanuc {

namespace {

constexpr size_t kDefaultStreamMotionIndex = 5;
// Location of the IO mappings file on the Fanuc controller.
constexpr absl::string_view kRemoteIoMappingsFile = "MD:\\DIOCFGSV.IO";
// Location of the backup directory on the Fanuc controller. This used to be
// `FRA:`, but that drive is not accessible anymore on the R-50iA.
constexpr absl::string_view kRemoteFlowstateBackupDirectory =
    "FR:\\flowstate\\";
// Name of the IO mappings backup file without extension.
constexpr absl::string_view kIoMappingsBackupFileWithoutExtension =
    "DIOCFGSV_IO";

// Precision used for float comparisons of float32 configuration variables.
// Float32 guarantees 6-9 digits of precision.
constexpr float kFloatPrecision = 1e-6;

// Default minimum patch versions for FANUC controllers.
constexpr int kDefaultMinPatchR30iBPlus = 53;
constexpr int kDefaultMinPatchR50iA = 30;

// Ordered list of model-specific minimum patch version overrides.
// The first matching rule for the controller type and robot model pattern
// applies.
const std::vector<RobotModelVersionOverride>
    kDefaultRobotModelVersionOverrides = {
        {.control_box_version = FanucControlBoxVersion::kR30iBPlus,
         .robot_model_pattern = "CRX",
         .min_patch = 90},
        {.control_box_version = FanucControlBoxVersion::kR50iA,
         .robot_model_pattern = "CRX",
         .min_patch = 30},
};

// Ordered list of disallowed model-specific version combination rules.
const std::vector<DisallowedRobotModelVersionRule>
    kDefaultDisallowedRobotModelVersionRules = {};

}  // namespace

int GetMinimumPatchVersion(
    const FanucControlBoxVersion control_box_version,
    const absl::string_view robot_model,
    const absl::Span<const RobotModelVersionOverride> overrides) {
  const absl::Span<const RobotModelVersionOverride> rules =
      overrides.empty()
          ? absl::MakeConstSpan(kDefaultRobotModelVersionOverrides)
          : overrides;
  RE2::Options options;
  options.set_case_sensitive(false);
  for (const auto& override_rule : rules) {
    if (override_rule.control_box_version == control_box_version &&
        RE2::PartialMatch(robot_model,
                          RE2(override_rule.robot_model_pattern, options))) {
      return override_rule.min_patch;
    }
  }
  switch (control_box_version) {
    case FanucControlBoxVersion::kR30iBPlus:
      return kDefaultMinPatchR30iBPlus;
    case FanucControlBoxVersion::kR50iA:
      return kDefaultMinPatchR50iA;
    case FanucControlBoxVersion::kUnknown:
    default:
      return 0;
  }
}

std::optional<DisallowedRobotModelVersionRule> GetMatchingDisallowedVersionRule(
    const FanucControlBoxVersion control_box_version,
    const absl::string_view robot_model, const int patch,
    const absl::Span<const DisallowedRobotModelVersionRule> denylist) {
  const absl::Span<const DisallowedRobotModelVersionRule> rules =
      denylist.empty()
          ? absl::MakeConstSpan(kDefaultDisallowedRobotModelVersionRules)
          : denylist;
  RE2::Options options;
  options.set_case_sensitive(false);
  for (const auto& rule : rules) {
    if (rule.control_box_version == control_box_version &&
        patch >= rule.min_disallowed_patch &&
        patch <= rule.max_disallowed_patch &&
        RE2::PartialMatch(robot_model,
                          RE2(rule.robot_model_pattern, options))) {
      return rule;
    }
  }
  return std::nullopt;
}

// Returns the configuration values that need to be set on the FANUC controller
// to make the robot work with ICON.
std::vector<ConfigurationValue> FanucR30iBPlusConfigurationValues(
    absl::string_view robot_model, const int16_t filter_length) {
  // Note: If you change anything here, please also update the variable list in
  // the public FANUC HWM documentation.
  auto config_values = std::vector<ConfigurationValue>{
      // Physical network port used for Stream Motion.
      {.name = kStreamMotionNetworkPort,
       .variable_name = "$STMO.$PHYS_PORT",
       .desired_value = (int16_t)2},
      // Stream motion task priority.
      {.name = kStreamMotionTaskPriority,
       .variable_name = "$STMO.$STCM_PRI",
       .desired_value = (int16_t)25},
      // Stream motion task priority.
      {.name = kStreamMotionTaskPriority2,
       .variable_name = "$STMO.$STCR_PRI",
       .desired_value = (int16_t)25},
      // This is the maximum number of command packets that can be kept
      // unprocessed on FANUC side (Minimum value 2, Maximum value 10).
      {.name = kStreamMotionPacketStack,
       .variable_name = "$STMO.$PKT_STACK",
       .desired_value = (int16_t)3},
      // 1 means use dynamic limits, i.e. limits based on current robot
      // pose. 0 means use static limits.
      {.name = kStreamMotionLimitMode,
       .variable_name = "$STMO_GRP[1].$LMT_MODE",
       .desired_value = (int16_t)0},
      // If a value greater than 1 is set, smoothing by a moving average is
      // applied to the destination positions of the command packets.
      // The larger the value, the smoother the path, but the greater the
      // deviation from the destination positions of the command packet.
      {.name = kStreamMotionFilterLength,
       .variable_name = "$STMO_GRP[1].$FLTR_LN",
       .desired_value = filter_length},
      // The robot starts moving after the unprocessed command packets have
      // accumulated to this value (Minimum value 1, Maximum value
      // $PKT_STACK-1). A value > 1 acts as a buffer that helps with the jittery
      // cycle of the FANUC controller.
      {.name = kStreamMotionStartMove,
       .variable_name = "$STMO.$START_MOVE",
       .desired_value = (int16_t)2},
      // If $SHELL_CFG.$USE_ABORT is TRUE (1), the UOP CYCLE STOP signal will
      // abort the program at the end of the current cycle.
      // When "CSTOPI for ABORT" is TRUE, turning the CSTOPI signal ON
      // immediately aborts the program in execution.
      {.name = kShellCfgUseAbort,
       .variable_name = "$SHELL_CFG.$USE_ABORT",
       .desired_value = (int16_t)1},
      // If $SHELL_CFG.$CSTOPI_ALL is TRUE (1), all tasks are aborted when the
      // CSTOPI signal is turned ON. Otherwise, only the current task is
      // aborted, which can lead to "task is already locked" errors.
      {.name = kShellCfgCstopiAll,
       .variable_name = "$SHELL_CFG.$cstopi_all",
       .desired_value = (int16_t)1},
      // Enable external user input signals. This system variable has inverted
      // logic and is therefore set to 0 (FALSE) to enable user input signals.
      {.name = kOpworkUopDisable,
       .variable_name = "$OPWORK.$uop_disable",
       .desired_value = (int16_t)0},
      // 1 means enable remote control.
      {.name = kRemoteCfgRemoteType,
       .variable_name = "$REMOTE_CFG.$REMOTE_TYPE",
       .desired_value = (int16_t)1},
      // If $IO_AUTO_CFG is TRUE(1), any digital or analog ports that have not
      // been assigned will have assignments generated automatically at
      // power-up. If set to FALSE(0), these assignments will not be made.
      {.name = kIoAutoCfg,
       .variable_name = "$IO_AUTO_CFG",
       .desired_value = (int16_t)0},
      // Turn off (0) auto mapping of user input signals when turning on the
      // robot controller PC.
      {.name = kIoAutoUop,
       .variable_name = "$IO_AUTO_UOP",
       .desired_value = (int16_t)0},
      // Configures the program selection mode to use the PNS programs.
      {.name = kProgramSelectionMode,
       .variable_name = "$SHELL_CFG.$SEL_TYPE",
       .desired_value = (int16_t)1},
  };
  // To not break existing solutions and in case something is wrong with the
  // robot model check, the user can leave the robot model string empty.
  // Note that this is the base mechanical model name (e.g. M-10iD/12) rather
  // than the application-specific model (e.g. ARC Mate).
  if (!robot_model.empty()) {
    config_values.push_back(
        // The name of the robot model. To check that the connected robot is the
        // robot configured in Flowstate.
        {.name = kRobotModel,
         .variable_name = "$SCR_GRP[1].$robot_model",
         .desired_value = std::string(robot_model),
         .mode = ConfigurationValue::Mode::kVerification});
  } else {
    config_values.push_back(
        // The name of the robot model. Always mapped so the active robot model
        // can be read from the controller for model-specific checks.
        {.name = kRobotModel,
         .variable_name = "$SCR_GRP[1].$robot_model",
         .desired_value = std::string(kMaxRobotModelNameLength, '\0'),
         .mode = ConfigurationValue::Mode::kMapping});
  }
  return config_values;
}

// Returns the configuration values that need to be set on the FANUC controller
// to make the robot work with ICON.
std::vector<ConfigurationValue> FanucR50iAConfigurationValues(
    absl::string_view robot_model, const int16_t filter_length) {
  // Note: If you change anything here, please also update the variable list in
  // the public FANUC HWM documentation.
  // Entries that only have the name set mean that are not supported on the
  // control box version. To signal that they havent just been forgotten but on
  // purpose skipped.
  auto config_values = std::vector<ConfigurationValue>{
      // Physical network port used for Stream Motion. Not Available on R50iA.
      {.name = kStreamMotionNetworkPort},
      // Stream motion task priority. Not Available on R50iA.
      {.name = kStreamMotionTaskPriority},
      // Stream motion task priority. Not Available on R50iA.
      {.name = kStreamMotionTaskPriority2},
      // This is the maximum number of command packets that can be kept
      // unprocessed on FANUC side (Minimum value 2, Maximum value 10).  Not
      // Available on R50iA.
      {.name = kStreamMotionPacketStack},
      // 1 means use dynamic limits, i.e. limits based on current robot
      // pose. 0 means use static limits. Not Available on R50iA.
      {.name = kStreamMotionLimitMode},
      // If a value greater than 1 is set, smoothing by a moving average is
      // applied to the destination positions of the command packets.
      // The larger the value, the smoother the path, but the greater the
      // deviation from the destination positions of the command packet. Not
      // Available on R50iA.
      {.name = kStreamMotionFilterLength},
      // The robot starts moving after the unprocessed command packets have
      // accumulated to this value (Minimum value 1, Maximum value
      // $PKT_STACK-1). A value > 1 acts as a buffer that helps with the jittery
      // cycle of the FANUC controller. Not Available on R50iA.
      {.name = kStreamMotionStartMove},
      // If $UOP.$USE_ABORT is TRUE (1), the UOP CYCLE STOP signal will
      // abort the program at the end of the current cycle.
      // When "CSTOPI for ABORT" is TRUE, turning the CSTOPI signal ON
      // immediately aborts the program in execution.
      {.name = kShellCfgUseAbort,
       .variable_name = "$UOP.CSTOPI_FOR_ABORT",
       .desired_value = (int16_t)1},
      // If $UOP.ABORT_ALL_PROGRAMS_BY_CSTOPI is TRUE (1), all tasks are aborted
      // when the CSTOPI signal is turned ON. Otherwise, only the current task
      // is aborted, which can lead to "task is already locked" errors.
      {.name = kShellCfgCstopiAll,
       .variable_name = "$UOP.ABORT_ALL_PROGRAMS_BY_CSTOPI",
       .desired_value = (int16_t)1},
      // Enable external user input signals. This DataID variable has inverted
      // logic and is therefore set to 0 (FALSE) to enable user input signals.
      {.name = kOpworkUopDisable,
       .variable_name = "$UOP.ENABLE_UI_SIGNALS",
       .desired_value = (int16_t)1},
      // 1 means enable remote control.
      {.name = kRemoteCfgRemoteType,
       .variable_name = "$REMOTE_LOCAL_START.MODE",
       .desired_value = (int16_t)1},
      // If $IO_SETTINGS.IO_AUTO_ASSIGNMENT_ENABLE is TRUE(1), any digital or
      // analog ports that have not been assigned will have assignments
      // generated automatically at power-up. If set to FALSE(0), these
      // assignments will not be made.
      {.name = kIoAutoCfg,
       .variable_name = "$IO_SETTINGS.IO_AUTO_ASSIGNMENT_ENABLE",
       .desired_value = (int16_t)0},
      // Turn off (0) auto mapping of user input signals when turning on the
      // robot controller PC.
      {.name = kIoAutoUop,
       .variable_name = "$UOP.AUTO_ASSIGNMENT_ENABLED",
       .desired_value = (int16_t)0},
      // Configures the program selection mode to use the PNS programs.
      {.name = kProgramSelectionMode,
       .variable_name = "$PROGRAM_SELECT.MODE",
       .desired_value = (int16_t)1},
  };
  // To not break existing solutions and in case something is wrong with the
  // robot model check, the user can leave the robot model string empty.
  if (!robot_model.empty()) {
    config_values.push_back(
        // The name of the robot model. To check that the connected robot is the
        // robot configured in Flowstate. Note that this is the base mechanical
        // model name (e.g. M-10iD/12) rather than the application-specific
        // model (e.g. ARC Mate).
        {.name = kRobotModel,
         .variable_name = "$MOTION_GROUP_CONFIG.ROBOT_ID[1]",
         .desired_value = std::string(robot_model),
         .mode = ConfigurationValue::Mode::kVerification});
  } else {
    config_values.push_back(
        // The name of the robot model. Always mapped so the active robot model
        // can be read from the controller for model-specific checks. Note that
        // this is the base mechanical model name (e.g. M-10iD/12) rather than
        // the application-specific model (e.g. ARC Mate).
        {.name = kRobotModel,
         .variable_name = "$MOTION_GROUP_CONFIG.ROBOT_ID[1]",
         .desired_value = std::string(kMaxRobotModelNameLength, '\0'),
         .mode = ConfigurationValue::Mode::kMapping});
  }
  return config_values;
}

namespace {

class AddConfigValueVisitor {
 public:
  AddConfigValueVisitor(SystemVariableMappings& system_variable_mappings,
                        FanucIndex start_address,
                        const ConfigurationValue& config_value)
      : system_variable_mappings_(system_variable_mappings),
        start_address_(start_address),
        config_value_(config_value) {}

  absl::StatusOr<FanucIndex> operator()(int16_t desired_value) {
    return system_variable_mappings_.AddMapping(
        {start_address_, /*size=*/1, config_value_.variable_name,
         /*multiplier=*/kIntMappingMultiplier},
        config_value_.name);
  }

  absl::StatusOr<FanucIndex> operator()(int32_t desired_value) {
    return system_variable_mappings_.AddMapping(
        {start_address_, /*size=*/2, config_value_.variable_name,
         /*multiplier=*/kIntMappingMultiplier},
        config_value_.name);
  }

  absl::StatusOr<FanucIndex> operator()(float desired_value) {
    return system_variable_mappings_.AddMapping(
        {start_address_, /*size=*/2, config_value_.variable_name,
         /*multiplier=*/kFloatMappingMultiplier},
        config_value_.name);
  }

  absl::StatusOr<FanucIndex> operator()(std::string desired_value) {
    return system_variable_mappings_.AddMapping(
        {start_address_, StringSizeTo16BitWordCount(desired_value.size()),
         config_value_.variable_name,
         /*multiplier=*/kIntMappingMultiplier},
        config_value_.name);
  }

 private:
  SystemVariableMappings& system_variable_mappings_;
  FanucIndex start_address_;
  const ConfigurationValue& config_value_;
};

class VerificationVisitor {
 public:
  explicit VerificationVisitor(
      const PartialHoldingRegisters& partial_holding_registers,
      const ConfigurationValue& config_value,
      const SystemVariableMapping& mapping, OpcuaIndex index)
      : partial_holding_registers_(partial_holding_registers),
        config_value_(config_value),
        mapping_(mapping),
        index_(index) {}

  absl::StatusOr<intrinsic::icon::LogReport> operator()(
      float desired_value) const {
    intrinsic::icon::LogReport log_report;
    if (index_.value() > partial_holding_registers_.values.size()) {
      return absl::OutOfRangeError(absl::StrCat(
          "Index ", index_.value(), " is out of range. Array size: ",
          partial_holding_registers_.values.size()));
    }
    const float value = Convert2Int16ToFloat(
        &partial_holding_registers_.values[index_.value()]);
    if (std::abs(value - desired_value) > kFloatPrecision) {
      return absl::FailedPreconditionError(
          absl::StrCat("Configuration mismatch: ", PrefixString(), value,
                       ", but must be ", desired_value, "."));
    }
    log_report.LogInfo(absl::StrCat(PrefixString(), value, ", as expected."));
    return log_report;
  }

  absl::StatusOr<intrinsic::icon::LogReport> operator()(
      int16_t desired_value) const {
    intrinsic::icon::LogReport log_report;
    if (index_.value() > partial_holding_registers_.values.size()) {
      return absl::OutOfRangeError(absl::StrCat(
          "Index ", index_.value(), " is out of range. Array size: ",
          partial_holding_registers_.values.size()));
    }
    const auto value = partial_holding_registers_.values[index_.value()];
    if (value != desired_value) {
      return absl::FailedPreconditionError(
          absl::StrCat("Configuration mismatch: ", PrefixString(), value,
                       ", but must be ", desired_value, "."));
    }
    log_report.LogInfo(absl::StrCat(PrefixString(), value, ", as expected."));
    return log_report;
  }

  absl::StatusOr<intrinsic::icon::LogReport> operator()(
      int32_t desired_value) const {
    intrinsic::icon::LogReport log_report;
    if (index_.value() > partial_holding_registers_.values.size()) {
      return absl::OutOfRangeError(absl::StrCat(
          "Index ", index_.value(), " is out of range. Array size: ",
          partial_holding_registers_.values.size()));
    }
    const int32_t value = Convert2Int16ToInt32(
        &partial_holding_registers_.values[index_.value()]);
    if (value != desired_value) {
      return absl::FailedPreconditionError(
          absl::StrCat("Configuration mismatch: ", PrefixString(), value,
                       ", but must be ", desired_value, "."));
    }
    log_report.LogInfo(absl::StrCat(PrefixString(), value, ", as expected."));
    return log_report;
  }

  absl::StatusOr<intrinsic::icon::LogReport> operator()(
      std::string desired_value) const {
    intrinsic::icon::LogReport log_report;
    if (StringSizeTo16BitWordCount(desired_value.size()) > mapping_.size) {
      return absl::FailedPreconditionError(absl::StrCat(
          "String size ", desired_value.size(), " is too large for mapping ",
          config_value_.name, " with size ", mapping_.size, " 16 bit words"));
    }
    // Additional sanity check.
    INTR_RET_CHECK_GE(
        partial_holding_registers_.values.size(),
        index_.value() + StringSizeTo16BitWordCount(desired_value.size()));
    const std::string value(
        reinterpret_cast<const char*>(
            &partial_holding_registers_.values[index_.value()]),
        desired_value.size());
    if (value != desired_value) {
      return absl::FailedPreconditionError(
          absl::StrCat("Configuration mismatch: ", PrefixString(), "'", value,
                       "', but must be '", desired_value, "'."));
    }
    log_report.LogInfo(absl::StrCat(PrefixString(), value, ", as expected."));
    return log_report;
  }

 private:
  std::string PrefixString() const {
    return absl::StrCat(
        "Value of configuration variable '", config_value_.name, "' ('",
        config_value_.variable_name.value_or(kNoVariableSet.data()), "') is ");
  }
  const PartialHoldingRegisters& partial_holding_registers_;
  const ConfigurationValue& config_value_;
  const SystemVariableMapping& mapping_;
  const OpcuaIndex index_;
};

absl::StatusOr<intrinsic::icon::LogReport> BackupIoMappings(
    FtpClient& ftp_client, absl::Span<const uint8_t> file_content) {
  intrinsic::icon::LogReport log_report;
  const auto cd_status =
      ftp_client.ChangeDirectory(kRemoteFlowstateBackupDirectory);
  if (!cd_status.ok()) {
    INTR_RETURN_IF_ERROR(
        ftp_client.MakeDirectory(kRemoteFlowstateBackupDirectory));
  }
  auto backup_file_name =
      absl::StrCat(kRemoteFlowstateBackupDirectory,
                   kIoMappingsBackupFileWithoutExtension, ".bak");
  size_t backup_file_name_counter = 1;
  while (true) {
    INTR_ASSIGN_OR_RETURN(auto file_exists,
                          ftp_client.CheckFileExists(backup_file_name));
    if (!file_exists) {
      break;
    }
    constexpr size_t kMaxBackupFileNameCounter = 10;
    if (backup_file_name_counter > kMaxBackupFileNameCounter) {
      return absl::ResourceExhaustedError(
          absl::StrCat("Could not find a unique backup file name for ",
                       kRemoteIoMappingsFile,
                       ". Please manually delete some backup files in ",
                       kRemoteFlowstateBackupDirectory));
    }
    backup_file_name = absl::StrCat(kRemoteFlowstateBackupDirectory,
                                    kIoMappingsBackupFileWithoutExtension, "_",
                                    backup_file_name_counter, ".bak");
    backup_file_name_counter++;
  }

  log_report.LogInfo(absl::StrCat("Backing up ", kRemoteIoMappingsFile, " to ",
                                  backup_file_name, " with a size of ",
                                  file_content.size(), " bytes."));

  INTR_RETURN_IF_ERROR(ftp_client.UploadBinaryFile(
      backup_file_name,
      absl::MakeConstSpan(file_content.data(), file_content.size())));
  return log_report;
}

absl::StatusOr<intrinsic::icon::LogReport> SetupIoMappings(
    FtpClient& ftp_client, absl::string_view io_mappings_file) {
  intrinsic::icon::LogReport log_report;
  std::ifstream file(io_mappings_file.data(), std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    return absl::FailedPreconditionError(
        absl::StrCat("Could not open file: ", io_mappings_file));
  }

  std::vector<uint8_t> default_io_mapping;
  default_io_mapping.resize(file.tellg());
  file.seekg(0, std::ios::beg);
  file.read(reinterpret_cast<char*>(default_io_mapping.data()),
            default_io_mapping.size());

  INTR_ASSIGN_OR_RETURN(auto existing_io_mappings,
                        ftp_client.DownloadBinaryFile(kRemoteIoMappingsFile));
  if (existing_io_mappings == default_io_mapping) {
    log_report.LogInfo(
        "IO mappings on FANUC controller are already the default. No "
        "need to write them.");
    return log_report;
  }
  INTR_ASSIGN_OR_RETURN(auto io_log,
                        BackupIoMappings(ftp_client, existing_io_mappings));
  INTR_RETURN_IF_ERROR(ftp_client.UploadBinaryFile(
      kRemoteIoMappingsFile, absl::MakeConstSpan(default_io_mapping.data(),
                                                 default_io_mapping.size())));
  log_report.Append(io_log);
  log_report.LogInfo(absl::StrCat("Wrote Flowstate default IO mapping to ",
                                  kRemoteIoMappingsFile));
  return log_report;
}

}  // namespace

absl::Status FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
    SystemVariableMappings& system_variable_mappings,
    const std::vector<ConfigurationValue>& config_values) {
  FanucIndex start_address =
      system_variable_mappings.ComputeUsedHoldingRegisterRange().second +
      FanucIndex(1);  // Add one to get next address.

  for (const auto& config_value : config_values) {
    AddConfigValueVisitor visitor(system_variable_mappings, start_address,
                                  config_value);
    INTR_ASSIGN_OR_RETURN(start_address,
                          std::visit(visitor, config_value.desired_value));
  }
  return absl::OkStatus();
}

FanucVerificationAndSetupManager::FanucVerificationAndSetupManager(
    FanucVersion version, FanucOpcuaClient& opcua_client,
    absl::string_view ftp_address, uint16_t ftp_port,
    absl::string_view ftp_username, absl::string_view ftp_password,
    FanucIndex program_index, FanucIndex payload_index,
    absl::Duration cycle_duration,
    const std::vector<ConfigurationValue>& config_values,
    absl::string_view io_mappings_file)
    : version_(version),
      opcua_client_(opcua_client),
      config_values_(config_values),
      ftp_address_(ftp_address),
      ftp_port_(ftp_port),
      ftp_username_(std::string(ftp_username)),
      ftp_password_(std::string(ftp_password)),
      program_index_(program_index),
      payload_index_(payload_index),
      cycle_duration_(cycle_duration),
      io_mappings_file_(io_mappings_file) {}

absl::StatusOr<intrinsic::icon::LogReport>
FanucVerificationAndSetupManager::Verify(
    const absl::Span<const ::intrinsic_proto::icon::
                         FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features) {
  intrinsic::icon::LogReport log_report;
  log_report.LogInfo("Verifying configuration");
  INTR_ASSIGN_OR_RETURN(const PartialHoldingRegisters partial_holding_registers,
                        opcua_client_.ReadPartialHoldingRegisters());

  if (IsFeatureEnabled(disabled_features,
                       ::intrinsic_proto::icon::FanucConfig::
                           VerificationAndSetupConfig::SYSTEM_VARIABLES)) {
    auto verify_config_value =
        [&](const ConfigurationValue& config_value) -> absl::Status {
      INTR_ASSIGN_OR_RETURN(
          const SystemVariableMapping& mapping,
          opcua_client_.GetSystemVariableMappings()->GetMapping(
              config_value.name));
      const OpcuaIndex index = ToOpcuaIndex(mapping.address);
      if (index.value() + mapping.size >
          partial_holding_registers.values.size()) {
        return absl::OutOfRangeError(absl::StrCat(
            "Mapping entry '", config_value.name, "' is out of range. Index: ",
            index.value(), " size: ", mapping.size,
            " array size: ", partial_holding_registers.values.size()));
      }
      if (!config_value.variable_name.has_value()) {
        log_report.LogInfo(absl::StrCat(
            "Variable for '", config_value.name,
            "' does not exist on this controller version. Skipping."));
      } else {
        VerificationVisitor visitor(partial_holding_registers, config_value,
                                    mapping, index);
        const auto status = std::visit(visitor, config_value.desired_value);
        if (status.ok()) {
          log_report.Append(*status);
        } else {
          log_report.LogError(status.status().message());
        }
      }
      return absl::OkStatus();
    };

    for (const ConfigurationValue& config_value : config_values_) {
      if (config_value.mode == ConfigurationValue::Mode::kMapping) {
        continue;
      }
      INTR_RETURN_IF_ERROR(verify_config_value(config_value));
    }

    // Check that the cycle duration is the same as the one configured in
    // Flowstate. We are doing this extra, because
    // 1. The user can change the cycle time on the robot without restarting the
    //    HWM
    // 2. It's not always a configuration error on Flowstate side, but can also
    //    be a configuration error on robot side. We do not know which side is
    //    responsible for the mismatch.
    const auto cycle_duration_or = opcua_client_.GetCycleDuration();
    if (absl::IsUnavailable(cycle_duration_or.status())) {
      LOG(INFO)
          << "Cycle duration not available on this controller - skipping check";
    } else if (!cycle_duration_or.ok()) {
      return cycle_duration_or.status();
    } else {
      const auto cycle_duration = *cycle_duration_or;
      if (cycle_duration == absl::ZeroDuration()) {
        LOG(WARNING) << "Could not read cycle duration from FANUC controller.";
      } else if ((cycle_duration != cycle_duration_)) {
        log_report.LogError(absl::StrCat(
            "Configured cycle duration is ", cycle_duration_,
            ", but FANUC reports ", cycle_duration, ". Please align."));
      }
    }

    INTR_ASSIGN_OR_RETURN(auto robot_control_box_uptime,
                          GetRobotControlBoxUptime());
    // Print the uptime so that we have an idea if the user rebooted the robot
    // controller after doing the setup. An automated check is difficult, since
    // we don't know when the user did the last setup since the HWM can be
    // restarted for other reasons.
    log_report.LogInfo(
        absl::StrCat("FANUC control box uptime: ", robot_control_box_uptime));
  } else {
    log_report.LogInfo("Configuration variable verification is disabled.");
  }
  if (IsFeatureEnabled(disabled_features,
                       ::intrinsic_proto::icon::FanucConfig::
                           VerificationAndSetupConfig::VERIFY_TP_PROGRAM)) {
    absl::StatusOr<intrinsic::icon::LogReport> verify_tp_program_status =
        [&]() -> absl::StatusOr<intrinsic::icon::LogReport> {
      INTR_ASSIGN_OR_RETURN(
          auto ftp_client, fanuc::FtpClient::Create(FtpClient::FtpClientOptions{
                               .host = ftp_address_,
                               .port = ftp_port_,
                               .username = ftp_username_,
                               .password = ftp_password_,
                           }));
      return DownloadAndVerifyProgram(*ftp_client);
    }();
    if (verify_tp_program_status.ok()) {
      log_report.Append(*verify_tp_program_status);
    } else {
      log_report.LogError(verify_tp_program_status.status().message());
    }
  } else {
    log_report.LogInfo("Teach pendant program verification is disabled.");
  }

  if (IsFeatureEnabled(
          disabled_features,
          ::intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
              VERIFY_CONTROLLER_SOFTWARE_VERSION)) {
    log_report.Append(
        VerifyControllerSoftwareVersion(partial_holding_registers));
  } else {
    log_report.LogInfo("Controller software version verification is disabled.");
  }

  return log_report;
}

absl::StatusOr<intrinsic::icon::LogReport>
FanucVerificationAndSetupManager::Setup(
    const absl::Span<const ::intrinsic_proto::icon::
                         FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features) {
  intrinsic::icon::LogReport log_report;
  log_report.LogInfo("Setting up configuration");

  if (IsFeatureEnabled(disabled_features,
                       ::intrinsic_proto::icon::FanucConfig::
                           VerificationAndSetupConfig::SYSTEM_VARIABLES)) {
    log_report.LogInfo("Setting configuration variables");
    absl::flat_hash_map<std::string, SystemVariableValue> values;
    for (const ConfigurationValue& config_value : config_values_) {
      if (!config_value.variable_name.has_value() ||
          config_value.mode == ConfigurationValue::Mode::kVerification) {
        continue;
      }
      values[config_value.name] = config_value.desired_value;
    }
    INTR_ASSIGN_OR_RETURN(
        std::vector<PartialHoldingRegisters> batches,
        opcua_client_.GeneratePartialHoldingRegistersBatches(values));
    for (const PartialHoldingRegisters& batch : batches) {
      INTR_RETURN_IF_ERROR(opcua_client_.WritePartialHoldingRegisters(batch));
    }
    log_report.LogInfo("All configuration values written.");
  } else {
    log_report.LogInfo("Configuration variable setup is disabled.");
  }
  if (IsFeatureEnabled(disabled_features,
                       ::intrinsic_proto::icon::FanucConfig::
                           VerificationAndSetupConfig::WRITE_TP_PROGRAM) ||
      IsFeatureEnabled(disabled_features,
                       ::intrinsic_proto::icon::FanucConfig::
                           VerificationAndSetupConfig::WRITE_IO_MAPPINGS)) {
    const absl::Status tp_program_and_io_mappings_status =
        [this, disabled_features, &log_report]() -> absl::Status {
      INTR_ASSIGN_OR_RETURN(
          auto ftp_client, fanuc::FtpClient::Create(FtpClient::FtpClientOptions{
                               .host = ftp_address_,
                               .port = ftp_port_,
                               .username = ftp_username_,
                               .password = ftp_password_,
                           }));
      if (IsFeatureEnabled(disabled_features,
                           ::intrinsic_proto::icon::FanucConfig::
                               VerificationAndSetupConfig::WRITE_TP_PROGRAM)) {
        INTR_ASSIGN_OR_RETURN(auto program_path, MakeProgramPath());
        bool upload_program = true;
        // If it exists and is valid, we can go on. Otherwise, we ask the user
        // to delete/rename the program before running the setup procedure.
        const auto program_status_or_log_report =
            DownloadAndVerifyProgram(*ftp_client);
        if (absl::IsNotFound(program_status_or_log_report.status())) {
          upload_program = true;
        } else if (!program_status_or_log_report.ok() ||
                   (program_status_or_log_report.ok() &&
                    program_status_or_log_report->HasErrors())) {
          return absl::FailedPreconditionError(
              absl::StrCat("Program '", program_path,
                           "' already exists and is invalid. Please "
                           "delete/rename it before running the setup "
                           "procedure."));
        } else {
          log_report.Append(*program_status_or_log_report);
          upload_program = false;
        }

        if (upload_program) {
          INTR_ASSIGN_OR_RETURN(auto program_name, MakeProgramName());
          INTR_ASSIGN_OR_RETURN(auto program,
                                GenerateFlowstateTeachPendantProgram(
                                    program_name, payload_index_.value(),
                                    kDefaultStreamMotionIndex));
          log_report.LogInfo(absl::StrCat("Uploading program ", program_path));
          INTR_RETURN_IF_ERROR(
              ftp_client->UploadAsciiFile(program_path, program));
        } else {
          log_report.LogInfo(
              "Program already exists and is valid. Skipping upload.");
        }
      } else {
        log_report.LogInfo("Uploading FTP program is disabled.");
      }
      if (IsFeatureEnabled(disabled_features,
                           ::intrinsic_proto::icon::FanucConfig::
                               VerificationAndSetupConfig::WRITE_IO_MAPPINGS)) {
        INTR_ASSIGN_OR_RETURN(auto log_report_io_mappings,
                              SetupIoMappings(*ftp_client, io_mappings_file_));
        log_report.Append(log_report_io_mappings);
      } else {
        log_report.LogInfo("IO mappings setup is disabled.");
      }
      return absl::OkStatus();
    }();
    if (!tp_program_and_io_mappings_status.ok()) {
      log_report.LogError(tp_program_and_io_mappings_status.message());
    }
  }
  return log_report;
}

absl::StatusOr<std::string>
FanucVerificationAndSetupManager::GenerateFlowstateTeachPendantProgram(
    absl::string_view program_name, size_t payload_index,
    size_t stream_motion_index) {
  if (program_name.empty()) {
    return absl::InvalidArgumentError("Program name must not be empty.");
  }
  if (payload_index == 0 || payload_index > 10) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Payload index must be in range [1,10], but is ", payload_index, "."));
  }
  if (stream_motion_index == 0 || stream_motion_index > 16) {
    return absl::InvalidArgumentError(
        absl::StrCat("Stream motion index must be in range [1,16], but is ",
                     stream_motion_index, "."));
  }
  const absl::string_view program_template = R"(/PROG  $0
/ATTR
COMMENT		= "Flowstate";
VERSION		= 0;
PROTECT		= READ_WRITE;
DEFAULT_GROUP	= 1,*,*,*,*;
CONTROL_CODE	= 00000000 00000000;
/MN
   1:  OVERRIDE=100% ;
   2:  PAYLOAD[$1] ;
   3:  IBGN start[$2] ;
   4:  IBGN end[$2] ;
/POS
/END
)";
  return absl::Substitute(program_template, program_name, payload_index,
                          stream_motion_index);
}

intrinsic::icon::LogReport
FanucVerificationAndSetupManager::VerifyTeachPendantProgram(
    absl::string_view program) {
  intrinsic::icon::LogReport log_report;
  if (program.empty()) {
    log_report.LogError("Program is empty.");
    return log_report;
  }
  std::vector<std::string> lines = absl::StrSplit(program, '\n');
  bool found_mn = false;
  size_t i = 0;
  for (; i < lines.size(); ++i) {
    const auto& line = lines[i];
    if (absl::StartsWith(line, "/MN")) {
      found_mn = true;
      i++;
      break;
    }
  }
  if (!found_mn) {
    log_report.LogError("Program does not contain '/MN'.");
    return log_report;
  }
  bool override_found = false;
  bool payload_found = false;
  bool ibgn_start_found = false;
  bool ibgn_end_found = false;
  // Matches Commands like "1: J P[1]" or "1: L RP[1]".
  static const LazyRE2 kMotionCommandRegex = {R"(^\s*\d+:\s*[JL]\s+)"};

  for (; i < lines.size(); ++i) {
    const auto& line = lines[i];
    // Remove everything after the comment command.
    const std::string modified_line = line.substr(0, line.find("//"));
    if (absl::StrContains(modified_line, "OVERRIDE=100%")) {
      override_found = true;
      if (ibgn_start_found || ibgn_end_found) {
        log_report.LogError("OVERRIDE=100% must appear before IBGN.");
      }
    } else if (absl::StrContains(modified_line, "PAYLOAD[")) {
      payload_found = true;
      if (ibgn_start_found || ibgn_end_found) {
        log_report.LogError("PAYLOAD command must appear before IBGN.");
      }
    } else if (absl::StrContains(modified_line, "IBGN start[")) {
      if (ibgn_end_found) {
        log_report.LogError("IBGN start must appear before IBGN end.");
      }
      ibgn_start_found = true;

    } else if (absl::StrContains(modified_line, "IBGN end[")) {
      ibgn_end_found = true;

    } else if (RE2::PartialMatch(modified_line, *kMotionCommandRegex)) {
      log_report.LogError(absl::StrCat(
          "Program contains motion commands (J or L) on line ", modified_line));
    }
    if (absl::StartsWith(modified_line, "/POS")) {
      break;
    }
  }

  if (!override_found) {
    log_report.LogError("Program does not contain 'OVERRIDE=100%'.");
  }
  if (!payload_found) {
    log_report.LogError("Program does not contain 'PAYLOAD[X]'.");
  }
  if (!ibgn_start_found) {
    log_report.LogError("Program does not contain 'IBGN start[X]'.");
  }
  if (!ibgn_end_found) {
    log_report.LogError("Program does not contain 'IBGN end[X]'.");
  }
  return log_report;
}

absl::StatusOr<std::string> FanucVerificationAndSetupManager::MakeProgramName()
    const {
  if (program_index_.value() > 9999 || program_index_.value() <= 0) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Program index must be between 1 and 9999, but is ",
        program_index_.value(), ". Please align the configuration."));
  }
  return absl::StrFormat("PNS%04d", program_index_.value());
}

absl::StatusOr<std::string> FanucVerificationAndSetupManager::MakeProgramPath()
    const {
  INTR_ASSIGN_OR_RETURN(auto program_name, MakeProgramName());
  return absl::StrCat("MD:\\", program_name, ".LS");
}

intrinsic::icon::LogReport
FanucVerificationAndSetupManager::VerifyControllerSoftwareVersion(
    const PartialHoldingRegisters& partial_holding_registers) const {
  intrinsic::icon::LogReport log_report;
  if (version_.type == FanucControlBoxVersion::kUnknown) {
    log_report.LogError(absl::StrCat("FANUC controller version '",
                                     version_.raw_version,
                                     "' is unknown or unsupported."));
    return log_report;
  }

  const auto robot_model_or =
      MappingAccessor(opcua_client_)
          .GetString(kRobotModel, partial_holding_registers.values);
  if (!robot_model_or.ok()) {
    log_report.LogError(
        absl::StrCat("Failed to fetch robot model from controller: ",
                     robot_model_or.status().message()));
    return log_report;
  }

  std::string robot_model = *robot_model_or;
  // The robot model read from the controller is a null-terminated fixed-size
  // string. Truncate at the first null character and strip surrounding
  // whitespace.
  const auto null_pos = robot_model.find('\0');
  if (null_pos != std::string::npos) {
    robot_model.resize(null_pos);
  }
  robot_model = std::string(absl::StripAsciiWhitespace(robot_model));

  const auto disallowed_rule = GetMatchingDisallowedVersionRule(
      version_.type, robot_model, version_.patch);
  if (disallowed_rule.has_value()) {
    const std::string reason_suffix =
        disallowed_rule->reason.empty()
            ? "."
            : absl::StrCat(": ", disallowed_rule->reason, ".");
    log_report.LogError(
        absl::StrCat("FANUC controller version ", version_.raw_version,
                     " (patch ", version_.patch, ") is disallowed for robot '",
                     robot_model, "'", reason_suffix));
  }

  const int min_patch = GetMinimumPatchVersion(version_.type, robot_model);
  if (version_.patch < min_patch) {
    log_report.LogError(absl::StrCat(
        "Robot model is '", robot_model, "' and FANUC controller version is ",
        version_.raw_version, " (patch ", version_.patch,
        "), but minimum required version for robot '", robot_model,
        "' is patch ", min_patch, ". Please update the controller software."));
  } else if (!disallowed_rule.has_value()) {
    log_report.LogInfo(absl::StrCat(
        "Robot model is '", robot_model, "' and FANUC controller version is ",
        version_.raw_version, " (patch ", version_.patch, " >= ", min_patch,
        "), satisfying minimum version requirements."));
  }

  return log_report;
}

absl::StatusOr<intrinsic::icon::LogReport>
FanucVerificationAndSetupManager::DownloadAndVerifyProgram(
    FtpClient& ftp_client) const {
  INTR_ASSIGN_OR_RETURN(std::string program_path, MakeProgramPath());
  INTR_ASSIGN_OR_RETURN(auto program,
                        ftp_client.DownloadAsciiFile(program_path));
  // Convert FTP line endings to Unix line endings.
  program = absl::StrReplaceAll(program, {{"\r\n", "\n"}});
  return VerifyTeachPendantProgram(program);
}

bool FanucVerificationAndSetupManager::IsFeatureEnabled(
    const absl::Span<const ::intrinsic_proto::icon::
                         FanucConfig_VerificationAndSetupConfig_Feature>
        disabled_features,
    ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature
        feature) {
  return !absl::c_contains(disabled_features, feature);
}

absl::StatusOr<absl::Duration>
FanucVerificationAndSetupManager::GetRobotControlBoxUptime() {
  INTR_ASSIGN_OR_RETURN(const absl::Duration resolution,
                        UptimeResolution(version_.type));
  return opcua_client_.GetRobotControlBoxUptime(resolution);
}

}  // namespace fanuc
