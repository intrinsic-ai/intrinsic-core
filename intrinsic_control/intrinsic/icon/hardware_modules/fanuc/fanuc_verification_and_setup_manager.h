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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_MANAGER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_MANAGER_H_

#include <sys/stat.h>
#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_ftp_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/log_report.h"

namespace fanuc {

// The default filter length used on FANUC side.
constexpr int16_t kDefaultFilterLength = 8;
// Location of the IO mappings file in the local container.
inline constexpr absl::string_view kIoMappingsFile = "/data/DIOCFGSV.IO";
// Arbitrarily chosen to be larger than any robot model name, but not too
// large to unnecessarily increase the size of the holding registers.
constexpr int16_t kMaxRobotModelNameLength = 30;

// Human readable names for FANUC configuration variables. Used to identify the
// same option across multiple FANUC controller versions.
inline constexpr const char* kStreamMotionNetworkPort =
    "Stream Motion Network Port";
inline constexpr const char* kStreamMotionTaskPriority =
    "Stream Motion Task Priority";
inline constexpr const char* kStreamMotionTaskPriority2 =
    "Stream Motion Task Priority 2";
inline constexpr const char* kStreamMotionPacketStack =
    "Stream Motion Packet Stack";
inline constexpr const char* kStreamMotionLimitMode =
    "Stream Motion Limit Mode";
inline constexpr const char* kStreamMotionFilterLength =
    "Stream Motion Filter Length";
inline constexpr const char* kStreamMotionStartMove =
    "Stream Motion Start Move";
inline constexpr const char* kShellCfgUseAbort = "Shell Config Use Abort";
inline constexpr const char* kShellCfgCstopiAll = "Shell Config Cstopi All";
inline constexpr const char* kOpworkUopDisable = "Opwork Uop Disable";
inline constexpr const char* kRemoteCfgRemoteType = "Remote Config Remote Type";
inline constexpr const char* kIoAutoCfg = "IO Auto Config";
inline constexpr const char* kIoAutoUop = "IO Auto Uop";
inline constexpr const char* kProgramSelectionMode = "Program Selection Mode";
inline constexpr const char* kRobotModel = "Robot Model";

// A configuration value that is verified/set on the FANUC controller.
struct ConfigurationValue {
  enum class Mode {
    kMapping,
    kVerification,
    kSetup,
  };
  // The unique, descriptive name of this configuration value. Does not need to
  // correspond verbatim to anything on FANUC side.
  std::string name;
  // The name of the system variable or DATAID. If not set, this means this
  // value is not supported by this FANUC control box version.
  std::optional<std::string> variable_name;
  // The desired value of the system variable.
  SystemVariableValue desired_value;
  // The mode to use for verification and setup.
  Mode mode = Mode::kSetup;
};

// Generates the vector of configuration values for the FANUC R30iB+ controller
// that should be verified/written.
std::vector<ConfigurationValue> FanucR30iBPlusConfigurationValues(
    absl::string_view robot_model, int16_t filter_length);
// Generates the vector of configuration values for the FANUC R50iA controller
// that should be verified/written.
std::vector<ConfigurationValue> FanucR50iAConfigurationValues(
    absl::string_view robot_model, int16_t filter_length);

// An override rule that specifies a minimum patch version for a robot model
// matching the regular expression `robot_model_pattern` on a specific FANUC
// controller type.
struct RobotModelVersionOverride {
  // The FANUC control box version type to match (e.g. kR30iBPlus or kR50iA).
  FanucControlBoxVersion control_box_version = FanucControlBoxVersion::kUnknown;
  // Regular expression pattern to match against the robot model string (using
  // case-insensitive partial match).
  // Examples:
  // - "CRX" (matches any model containing "CRX", e.g. "CRX-10iA/L")
  // - "^CR-[0-9]+" (matches CR series models, e.g. "CR-35iA", without matching
  //   "CRX")
  std::string robot_model_pattern;
  // The minimum required patch version for this robot model.
  int min_patch = 0;
};

// Returns the minimum required patch version for the given FANUC controller
// type and robot model. If the robot model matches any robot model pattern in
// the override list, the first matching override is returned; otherwise, the
// default minimum patch for the controller type is returned.
int GetMinimumPatchVersion(
    FanucControlBoxVersion control_box_version, absl::string_view robot_model,
    absl::Span<const RobotModelVersionOverride> overrides = {});

// A rule that specifies a disallowed patch version or range of patch versions
// for a robot model matching the regular expression `robot_model_pattern` on a
// specific FANUC controller type.
struct DisallowedRobotModelVersionRule {
  // The FANUC control box version type to match (e.g. kR30iBPlus or kR50iA).
  FanucControlBoxVersion control_box_version = FanucControlBoxVersion::kUnknown;
  // Regular expression pattern to match against the robot model string (using
  // case-insensitive partial match).
  // Examples:
  // - "CRX" (matches any model containing "CRX", e.g. "CRX-10iA/L")
  // - "^CR-[0-9]+" (matches CR series models, e.g. "CR-35iA", without matching
  //   "CRX")
  std::string robot_model_pattern;
  // Minimum patch version in the disallowed range (inclusive).
  int min_disallowed_patch = 0;
  // Maximum patch version in the disallowed range (inclusive).
  int max_disallowed_patch = 0;
  // Optional reason or description why this version combination is disallowed.
  std::string reason;
};

// Checks if the given FANUC controller type, robot model, and patch version
// match any disallowed version rule in the provided denylist (or default
// denylist if omitted). Returns the matching rule if disallowed, or
// std::nullopt.
std::optional<DisallowedRobotModelVersionRule> GetMatchingDisallowedVersionRule(
    FanucControlBoxVersion control_box_version, absl::string_view robot_model,
    int patch, absl::Span<const DisallowedRobotModelVersionRule> denylist = {});

// This is needed to mock the class for testing.
class FanucVerificationAndSetupManagerInterface {
 public:
  virtual ~FanucVerificationAndSetupManagerInterface() = default;
  virtual absl::StatusOr<absl::Duration> GetRobotControlBoxUptime() = 0;
  virtual absl::StatusOr<intrinsic::icon::LogReport> Verify(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features) = 0;
  virtual absl::StatusOr<intrinsic::icon::LogReport> Setup(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features) = 0;
};

class FanucVerificationAndSetupManager
    : public FanucVerificationAndSetupManagerInterface {
 public:
  // `version` shall contain the version of the connected FANUC control box.
  // `robot_model` is the expected robot model name that is active on the robot.
  // If `robot_model` is empty, the robot model verification is disabled.
  // `cycle_duration` is the expected cycle duration that is active on the
  // robot. `filter_length` is the expected filter length that is active on the
  // robot.
  explicit FanucVerificationAndSetupManager(
      FanucVersion version, FanucOpcuaClient& opcua_client,
      absl::string_view ftp_address, uint16_t ftp_port,
      absl::string_view ftp_username, absl::string_view ftp_password,
      FanucIndex program_index, FanucIndex payload_index,
      absl::Duration cycle_duration,
      const std::vector<ConfigurationValue>& config_values,
      absl::string_view io_mappings_file = kIoMappingsFile);

  // Returns the uptime of the robot control box.
  // Returns an error if there are general, unexpected errors, like no
  // connection to the robot.
  absl::StatusOr<absl::Duration> GetRobotControlBoxUptime() override;

  // Adds the required system variable mappings needed for verification and
  // setup to the given `system_variable_mappings`. This function does not read
  // the values from the robot, but only adds the mapping configurations.
  static absl::Status EnrichSystemVariableMappings(
      SystemVariableMappings& system_variable_mappings,
      const std::vector<ConfigurationValue>& config_values);

  // Checks on the FANUC controller if the required system variables are set
  // correctly on the robot and generates a list of log messages in the process.
  // Returns a list of log messages with severity indicating mismatches between
  // the expected and actual configuration values. Returns an error if there are
  // general, unexpected errors, e.g. the robot is not connected.
  absl::StatusOr<intrinsic::icon::LogReport> Verify(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features) override;

  // Sets all required system variables on the robot. Returns a list of log
  // messages with severity. In case this log does not contain any error
  // messages the setup was successful. Returns an error status if
  // there are general, unexpected errors, like no connection to the robot.
  absl::StatusOr<intrinsic::icon::LogReport> Setup(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features) override;

  // Verifies that the given teach pendant program is valid.
  // Returns a log report that contains more detailed information about the
  // detected errors if any.
  // The program must contain:
  // - `/MN`
  // - `OVERRIDE=100%` before any `IBGN` command
  // - `PAYLOAD[X]` before any `IBGN` command
  // - `IBGN start[X]`
  // - `IBGN end[X]`
  // - No motion commands (J or L)
  static intrinsic::icon::LogReport VerifyTeachPendantProgram(
      absl::string_view program);

  // Generates a Flowstate teach pendant program for the given `program_name`
  // and `payload_index`. The program sets the override to 100% and calls the
  // payload with the given index.
  // Returns an error if the `program_name` is empty or the `payload_index` is
  // zero.
  static absl::StatusOr<std::string> GenerateFlowstateTeachPendantProgram(
      absl::string_view program_name, size_t payload_index,
      size_t stream_motion_index = 5);

 private:
  // Returns true if the given `feature` is enabled.
  static bool IsFeatureEnabled(
      absl::Span<const ::intrinsic_proto::icon::
                     FanucConfig_VerificationAndSetupConfig_Feature>
          disabled_features,
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature
          feature);

  // Generates a program name for the given `program_index_`.
  // Returns an InvalidArgumentError if the `program_index_` is out of range
  // [1,9999].
  absl::StatusOr<std::string> MakeProgramName() const;
  // Generates an FTP program path for the given `program_index_`.
  // Returns an InvalidArgumentError if `MakeProgramName` fails.
  absl::StatusOr<std::string> MakeProgramPath() const;
  // Downloads and verifies the program with the given `ftp_client`. The program
  // index is determined by `program_index_`.
  // Returns an error if `MakeProgramPath` fails, the FTP download fails, or if
  // `VerifyTeachPendantProgram` fails.
  absl::StatusOr<intrinsic::icon::LogReport> DownloadAndVerifyProgram(
      FtpClient& ftp_client) const;

  // Verifies that the controller software version meets minimum version
  // requirements and does not match any disallowed version rules.
  intrinsic::icon::LogReport VerifyControllerSoftwareVersion(
      const PartialHoldingRegisters& partial_holding_registers) const;

  // The version of the connected FANUC control box as given in the constructor.
  FanucVersion version_;
  FanucOpcuaClient& opcua_client_;
  const std::vector<ConfigurationValue> config_values_;
  // The FTP address of the robot.
  std::string ftp_address_;
  // The FTP port of the robot.
  uint16_t ftp_port_;
  // The FTP username to use to connect to the robot's FTP server.
  std::string ftp_username_;
  // The FTP password to use to connect to the robot's FTP server.
  std::string ftp_password_;
  // The index of the program to be checked and written on the robot.
  const FanucIndex program_index_;
  // The index of the payload to be used on the robot.
  const FanucIndex payload_index_;
  // The cycle duration that is expected to be active on the robot.
  const absl::Duration cycle_duration_;
  // The path to the IO mappings file on the local host, e,g. in the container.
  std::string io_mappings_file_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_VERIFICATION_AND_SETUP_MANAGER_H_
