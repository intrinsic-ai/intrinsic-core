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

#include <sys/types.h>

#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "fanuc_verification_and_setup_manager.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "opcua_client_utils.h"

ABSL_FLAG(std::string, server, "127.0.0.1",
          "Address of the OPCUA server running on the FANUC robot controller.");
ABSL_FLAG(uint16_t, ftp_port, 21, "FTP server port.");
ABSL_FLAG(std::string, username, "", "FTP server username.");
ABSL_FLAG(std::string, password, "", "FTP server password.");

ABSL_FLAG(std::string, csv_output_file, "trajectory.csv",
          "File to write the trajectory to.");

constexpr absl::string_view kSetPayloadAction = "set_payload";
constexpr absl::string_view kGetPayloadAction = "get_payload";
constexpr absl::string_view kRecordTrajectoryAction = "record_trajectory";
constexpr absl::string_view kPrintMappingsAndHoldingRegistersAction =
    "print_mappings_and_holding_registers";
constexpr absl::string_view kVerifyConfigurationAction = "verify_configuration";
constexpr absl::string_view kSetupConfigurationAction = "setup_configuration";
constexpr absl::string_view kPrintUserInputSignals = "print_uis";
constexpr absl::string_view kChangeUserInput = "change_ui";
constexpr absl::string_view kSelectProgram = "select_program";
constexpr absl::string_view kPulseDo = "pulse_do";

ABSL_FLAG(std::string, action, "",
          absl::StrCat("Action to perform. One of: ",
                       absl::StrJoin({kSetPayloadAction, kGetPayloadAction,
                                      kRecordTrajectoryAction,
                                      kPrintMappingsAndHoldingRegistersAction,
                                      kVerifyConfigurationAction,
                                      kSetupConfigurationAction,
                                      kPrintUserInputSignals, kChangeUserInput,
                                      kSelectProgram, kPulseDo},
                                     ", "),
                       "."));

ABSL_FLAG(std::string, robot_model, "LRM200iD",
          "Robot model to use. Some actions require this to be set to the "
          "correct value.");

ABSL_FLAG(int, program_id, 3,
          "Program id to select. Some actions require this to be set to the "
          "correct value.");

ABSL_FLAG(absl::Duration, cycle_duration, absl::Milliseconds(8),
          "Cycle duration as configured in the FANUC controller.");

ABSL_FLAG(uint16_t, filter_length, 8,
          "Filter length as configured in the FANUC controller.");

ABSL_FLAG(uint16_t, io_index, 1,
          "Index of the IO to be used, if the current action uses any. Index "
          "must be > 0.");

const char kUsage[] =
    "FANUC OPCUA demo client that allows to quickly test our OPCUA client "
    "without having to start the hardware module.\n\nSet up port-forwarding "
    "like this:\n inctl ssh --project <project> --cluster <cluster> "
    "--nodename <nodename> --no-tofu -- -L 4880:192.170.10.1:4880 ";

namespace {

constexpr absl::Duration kPulseDuration = absl::Milliseconds(300);

constexpr intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature
    kDisableFtpAccess[] = {::intrinsic_proto::icon::FanucConfig::
                               VerificationAndSetupConfig::VERIFY_TP_PROGRAM,
                           ::intrinsic_proto::icon::FanucConfig::
                               VerificationAndSetupConfig::WRITE_TP_PROGRAM,
                           ::intrinsic_proto::icon::FanucConfig::
                               VerificationAndSetupConfig::WRITE_IO_MAPPINGS};

std::atomic<bool> shutdown_requested = false;
void ShutdownSignalHandler(int sig) {
  if (sig == SIGTERM || sig == SIGINT) {
    shutdown_requested = true;
  }
}

absl::Status RecordTrajectory(fanuc::FanucOpcuaClient& opcua_client,
                              absl::string_view csv_output_file) {
  std::ofstream csv_file(csv_output_file.data());
  csv_file << "Time, ";
  INTR_ASSIGN_OR_RETURN(auto commanded_joint_positions,
                        opcua_client.CommandedJointPositions());

  int i = 1;
  csv_file << absl::StrJoin(commanded_joint_positions, ", ",
                            [&i](std::string* out, double joint) {
                              absl::StrAppend(out, "Joint", i++);
                            });

  csv_file << "\n";
  absl::Time start = absl::Now();
  while (!shutdown_requested) {
    INTR_ASSIGN_OR_RETURN(auto commanded_joint_positions,
                          opcua_client.CommandedJointPositions());
    auto timestamp = absl::ToDoubleSeconds(absl::Now() - start);
    const std::string commanded_joint_positions_str{
        absl::StrJoin(commanded_joint_positions, ", ")};
    csv_file << timestamp << "," << commanded_joint_positions_str << "\n";
    LOG(INFO) << timestamp << "s: Commanded joint positions: "
              << commanded_joint_positions_str;
  }
  return absl::OkStatus();
}

absl::Status SetPayload(fanuc::FanucOpcuaClient& opcua_client) {
  intrinsic::Pose3d cog;
  cog.translation() = intrinsic::eigenmath::Vector3d(0.002, 0.003, 0.004);
  INTR_ASSIGN_OR_RETURN(
      auto payload,
      intrinsic::RobotPayload::Create(
          6.8f, cog,
          intrinsic::eigenmath::Vector3d(0.1, 0.1, 0.1).asDiagonal()));
  INTR_RETURN_IF_ERROR(opcua_client.SetPayload(payload));

  LOG(INFO) << "Payload:\n" << opcua_client.GetPayload();
  LOG(INFO) << "Max Payload: " << opcua_client.GetMaxPayloadMass();
  return absl::OkStatus();
}

absl::Status GetPayload(fanuc::FanucOpcuaClient& opcua_client) {
  LOG(INFO) << "Payload:\n" << opcua_client.GetPayload();
  LOG(INFO) << "Max Payload: " << opcua_client.GetMaxPayloadMass();
  return opcua_client.CheckPayloadIndex();
}

absl::StatusOr<std::vector<fanuc::ConfigurationValue>> GetConfigurationValues(
    const fanuc::FanucControlBoxVersion control_box_version,
    absl::string_view robot_model, int16_t filter_length) {
  switch (control_box_version) {
    case fanuc::FanucControlBoxVersion::kR30iBPlus: {
      return fanuc::FanucR30iBPlusConfigurationValues(
          absl::GetFlag(FLAGS_robot_model), absl::GetFlag(FLAGS_filter_length));
      break;
    }
    case fanuc::FanucControlBoxVersion::kR50iA: {
      return fanuc::FanucR50iAConfigurationValues(
          absl::GetFlag(FLAGS_robot_model), absl::GetFlag(FLAGS_filter_length));
      break;
    }
    case fanuc::FanucControlBoxVersion::kUnknown:
    default:
      return absl::InternalError("Could not get FANUC control box version.");
  }
}

absl::Status PrintMappingsAndHoldingRegisters(
    fanuc::FanucOpcuaClient& opcua_client) {
  LOG(INFO) << "Mappings: \n"
            << opcua_client.GetSystemVariableMappings().value();
  INTR_ASSIGN_OR_RETURN(auto part_holding_registers,
                        opcua_client.ReadPartialHoldingRegisters());
  auto& holding_registers = part_holding_registers.values;
  for (int i = 0; i < holding_registers.size(); ++i) {
    LOG(INFO) << "H["
              << fanuc::ToFanucIndex(part_holding_registers.offset +
                                     fanuc::OpcuaIndex(i))
              << "]: " << holding_registers[i];
  }

  return absl::OkStatus();
}

absl::Status VerifyConfiguration(fanuc::FanucOpcuaClient& opcua_client,
                                 const fanuc::FanucVersion& fanuc_version) {
  INTR_ASSIGN_OR_RETURN(
      const auto config,
      GetConfigurationValues(fanuc_version.type,
                             absl::GetFlag(FLAGS_robot_model),
                             absl::GetFlag(FLAGS_filter_length)));
  fanuc::FanucVerificationAndSetupManager verification_and_setup_manager(
      fanuc_version, opcua_client, absl::GetFlag(FLAGS_server),
      absl::GetFlag(FLAGS_ftp_port), absl::GetFlag(FLAGS_username),
      absl::GetFlag(FLAGS_password),
      /*program_index=*/fanuc::FanucIndex(3),
      /*payload_index=*/fanuc::FanucIndex(1),
      absl::GetFlag(FLAGS_cycle_duration), config);
  INTR_ASSIGN_OR_RETURN(
      const auto log_report,
      verification_and_setup_manager.Verify(kDisableFtpAccess));
  if (log_report.HasErrors()) {
    return absl::FailedPreconditionError(
        absl::StrJoin(log_report.GetErrorMessages(), "\n"));
  }
  LOG(INFO) << "Verification succeeded!\nReport:\n"
            << absl::StrJoin(
                   log_report.GetLogMessages(), "\n",
                   [](std::string* out,
                      const ::intrinsic_proto::icon::SetupLogMessage& value) {
                     out->append(value.message());
                   });
  return absl::OkStatus();
}

absl::Status SetupConfiguration(fanuc::FanucOpcuaClient& opcua_client,
                                const fanuc::FanucVersion& fanuc_version) {
  INTR_ASSIGN_OR_RETURN(
      const auto config,
      GetConfigurationValues(fanuc_version.type,
                             absl::GetFlag(FLAGS_robot_model),
                             absl::GetFlag(FLAGS_filter_length)));
  fanuc::FanucVerificationAndSetupManager verification_and_setup_manager(
      fanuc_version, opcua_client, absl::GetFlag(FLAGS_server),
      absl::GetFlag(FLAGS_ftp_port), absl::GetFlag(FLAGS_username),
      absl::GetFlag(FLAGS_password),
      /*program_index=*/fanuc::FanucIndex(3),
      /*payload_index=*/fanuc::FanucIndex(1),
      absl::GetFlag(FLAGS_cycle_duration), config);
  INTR_ASSIGN_OR_RETURN(
      const auto log_messages,
      verification_and_setup_manager.Setup(kDisableFtpAccess));
  INTR_ASSIGN_OR_RETURN(
      const auto log_report,
      verification_and_setup_manager.Verify(kDisableFtpAccess));
  if (log_report.HasErrors()) {
    return absl::FailedPreconditionError(
        absl::StrJoin(log_report.GetErrorMessages(), "\n"));
  }
  LOG(INFO) << "Verification succeeded!\nReport:\n"
            << absl::StrJoin(log_report.GetLogMessages(), "\n");
  return absl::OkStatus();
}

absl::Status ChangeUserInput(fanuc::FanucOpcuaClient& opcua_client) {
  // Changes the UI signal to 1 and then back to 0 to showcase that the UI
  // signal can be changed.

  // The UI signal that should be changed.
  constexpr size_t kUiOffset = 0;
  auto mappings = opcua_client.GetSystemVariableMappings();
  INTR_RET_CHECK(mappings.has_value());
  INTR_ASSIGN_OR_RETURN(
      auto mapping, mappings->GetMapping(fanuc::kUserInputSignalsMappingName));
  const fanuc::OpcuaIndex holding_register_index =
      fanuc::ToOpcuaIndex(mapping.address) + fanuc::OpcuaIndex(kUiOffset);
  INTR_RETURN_IF_ERROR(
      opcua_client.WritePartialHoldingRegisters({{1}, holding_register_index}));

  absl::SleepFor(absl::Seconds(4));
  INTR_RETURN_IF_ERROR(
      opcua_client.WritePartialHoldingRegisters({{0}, holding_register_index}));
  return absl::OkStatus();
}

absl::Status PulseDo(fanuc::FanucOpcuaClient& opcua_client) {
  if (absl::GetFlag(FLAGS_io_index) == 0) {
    return absl::InvalidArgumentError("io_index must be > 0");
  }
  // Convert from FANUC index to OPCUA index.
  const fanuc::OpcuaIndex kDoIndex(absl::GetFlag(FLAGS_io_index) - 1);

  LOG(INFO) << "Setting " << kDoIndex.value() << " to 1";
  INTR_RETURN_IF_ERROR(opcua_client.WriteDigitalOutputs({{1}, kDoIndex}));

  absl::SleepFor(kPulseDuration);
  LOG(INFO) << "Setting " << kDoIndex.value() << " to 0";
  INTR_RETURN_IF_ERROR(opcua_client.WriteDigitalOutputs({{0}, kDoIndex}));
  return absl::OkStatus();
}

absl::Status PrintUserInputSignals(fanuc::FanucOpcuaClient& opcua_client) {
  // Offset of UI (UserInput) in Discrete Inputs array. Defined in the FANUC
  // OPCUA manual (B-83284EN-2/09).
  const fanuc::OpcuaIndex kUiOffset(20000);
  const size_t kUiSize = 18;
  INTR_ASSIGN_OR_RETURN(auto partial_discrete_inputs,
                        opcua_client.ReadPartialDiscreteIos(
                            fanuc::OpcuaIndex(kUiOffset), kUiSize));
  for (int i = 0; i < partial_discrete_inputs.values.size(); ++i) {
    LOG(INFO) << "UI["
              << fanuc::ToFanucIndex(partial_discrete_inputs.offset +
                                     fanuc::OpcuaIndex(i))
              << "]: " << partial_discrete_inputs.values[i];
  }
  return absl::OkStatus();
}
absl::Status SelectProgram(fanuc::FanucOpcuaClient& opcua_client) {
  INTR_RETURN_IF_ERROR(opcua_client.StopProgram());
  INTR_RETURN_IF_ERROR(
      opcua_client.SelectProgram(absl::GetFlag(FLAGS_program_id)));
  return absl::OkStatus();
}

absl::StatusOr<fanuc::FanucVersion> GetControlBoxVersion() {
  INTR_ASSIGN_OR_RETURN(const auto control_box_version_string,
                        fanuc::FanucOpcuaClient::GetControlBoxVersionString(
                            absl::GetFlag(FLAGS_server),
                            fanuc::kOpcuaDefaultPort, absl::Seconds(10)));
  LOG(INFO) << "version string: " << control_box_version_string;
  return fanuc::StringToFanucControlBoxVersion(control_box_version_string);
}

absl::Status Run() {
  INTR_ASSIGN_OR_RETURN(const auto fanuc_version, GetControlBoxVersion());
  const auto control_box_version = fanuc_version.type;
  auto payload_index = fanuc::kDefaultPayloadIndex;
  INTR_ASSIGN_OR_RETURN(
      const auto config,
      GetConfigurationValues(control_box_version,
                             absl::GetFlag(FLAGS_robot_model),
                             absl::GetFlag(FLAGS_filter_length)));
  fanuc::SystemVariableMappings system_variable_mappings;
  switch (control_box_version) {
    case fanuc::FanucControlBoxVersion::kR30iBPlus: {
      LOG(INFO) << "Controller version: R30iBPlus, patch: "
                << fanuc_version.patch;
      INTR_ASSIGN_OR_RETURN(system_variable_mappings,
                            fanuc::SystemVariableMappings::CreateForR30iBPlus(
                                fanuc::FanucIndex(1), payload_index));
      break;
    }
    case fanuc::FanucControlBoxVersion::kR50iA: {
      LOG(INFO) << "Controller version: R50iA, patch: " << fanuc_version.patch;
      INTR_ASSIGN_OR_RETURN(system_variable_mappings,
                            fanuc::SystemVariableMappings::CreateForR50iA(
                                fanuc::FanucIndex(1), payload_index));
      break;
    }
    case fanuc::FanucControlBoxVersion::kUnknown:
    default:
      return absl::InternalError("Could not get FANUC control box version.");
  }
  INTR_RETURN_IF_ERROR(
      fanuc::FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
          system_variable_mappings, config));
  INTR_ASSIGN_OR_RETURN(
      auto opcua_client,
      fanuc::FanucOpcuaClient::Create(
          absl::GetFlag(FLAGS_server), absl::Seconds(0.04), payload_index,
          system_variable_mappings, control_box_version));

  if (absl::GetFlag(FLAGS_action) == kSetPayloadAction) {
    return SetPayload(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kGetPayloadAction) {
    return GetPayload(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kRecordTrajectoryAction) {
    return RecordTrajectory(opcua_client, absl::GetFlag(FLAGS_csv_output_file));
  }
  if (absl::GetFlag(FLAGS_action) == kPrintMappingsAndHoldingRegistersAction) {
    return PrintMappingsAndHoldingRegisters(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kVerifyConfigurationAction) {
    return VerifyConfiguration(opcua_client, fanuc_version);
  }
  if (absl::GetFlag(FLAGS_action) == kSetupConfigurationAction) {
    return SetupConfiguration(opcua_client, fanuc_version);
  }
  if (absl::GetFlag(FLAGS_action) == kPrintUserInputSignals) {
    return PrintUserInputSignals(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kChangeUserInput) {
    return ChangeUserInput(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kSelectProgram) {
    return SelectProgram(opcua_client);
  }
  if (absl::GetFlag(FLAGS_action) == kPulseDo) {
    return PulseDo(opcua_client);
  }
  return absl::InvalidArgumentError(
      absl::StrCat("Unknown action: ", absl::GetFlag(FLAGS_action)));
}

}  // namespace

int main(int argc, char** argv) {
  InitIntrinsic(kUsage, argc, argv);

  // Handle SIGTERM, sent by Kubernetes to shut down.
  std::signal(SIGTERM, ShutdownSignalHandler);
  // Handle Ctrl+C to shut down.
  std::signal(SIGINT, ShutdownSignalHandler);

  QCHECK_OK(Run());
  return 0;
}
