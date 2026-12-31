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

#include "intrinsic/icon/hardware_modules/fanuc/fanuc_hardware_module.h"

#include <sys/types.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/base/thread_annotations.h"
#include "absl/cleanup/cleanup.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/synchronization/notification.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/control/algorithms/joint_limit_checker.h"
#include "intrinsic/icon/flatbuffers/flatbuffer_utils.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_interface_traits.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/hardware_module_registry.h"
#include "intrinsic/icon/hal/hardware_module_util.h"
#include "intrinsic/icon/hal/interfaces/force_sensor.fbs.h"
#include "intrinsic/icon/hal/interfaces/force_torque.fbs.h"
#include "intrinsic/icon/hal/interfaces/force_torque_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_limits.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_limits_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state_utils.h"
#include "intrinsic/icon/hal/interfaces/payload_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/payload_command_utils.h"
#include "intrinsic/icon/hal/interfaces/payload_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/payload_state_utils.h"
#include "intrinsic/icon/hal/interfaces/robot_payload_utils.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/hal/proto/hardware_module_inspection.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_inspection.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_service.h"
#include "intrinsic/icon/hardware_modules/fanuc/limit_provider_service.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_client_factory.h"
#include "intrinsic/icon/hardware_modules/joint_position_log_buffer.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"
#include "intrinsic/icon/proto/safety_status.pb.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/fixed_str_cat.h"
#include "intrinsic/icon/utils/fixed_string.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_guard.h"
#include "intrinsic/icon/utils/realtime_metrics.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/check_joint_limits.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/logging/data_logger_client.h"
#include "intrinsic/math/signals/phase_locked_loop.h"
#include "intrinsic/platform/common/buffers/rt_queue.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/rt_thread.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"
#include "intrinsic/util/thread/thread_utils.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "intrinsic/world/robot_payload/robot_payload_base.h"

namespace fanuc {

using ::intrinsic::icon::OkStatus;
using ::intrinsic::icon::RealtimeStatus;
using ::intrinsic::icon::RealtimeStatusOr;
using ::intrinsic_fbs::JointCommandedPosition;
using ::intrinsic_fbs::JointPositionCommand;
using ::intrinsic_fbs::JointPositionState;
using ::intrinsic_fbs::JointVelocityState;

static constexpr int kDof = 6;

// Desired size for the telemetry buffer. The ICON cycle duration will be slowly
// adjusted to fill the buffer to this size.
static constexpr ssize_t kTelemetryBufferTarget = 2;
// Duration after which we expect stream motion packets to have arrived after
// sending the start packet.
static constexpr absl::Duration kCommunicationStartTimeout = absl::Seconds(1);
// Timeout for reading the current command position from the controller.
static constexpr absl::Duration kReadCurrentCommandPositionTimeout =
    absl::Seconds(1);
// Target cycle duration for the OPC-UA update loop. The command position
// request can only be sent once every 100 ms otherwise "MOTN-604 ST: Too many
// packets received" is issued by the controller.
static constexpr absl::Duration kOpcuaTargetCycleDuration =
    absl::Milliseconds(200);
// Maximum number of events to keep in the event history. This is to avoid
// that the event history grows unbounded. Older events are pruned when the
// history reaches this size.
static constexpr size_t kEventHistoryMaxSize = 20;
// Number of cycles after which to check for stale data in the status packet
// when motion is enabled.
static constexpr int kCyclesUntilCheckingForStaleData = 50;

// Precision of phase alignment needed for EnableMotion to proceed.
constexpr absl::Duration kPhaseAlignmentPrecision = absl::Microseconds(100);
// Time until phase alignment needs to reach kPhaseAlignmentPrecision. With the
// default PLL time constant of 500 ms and a 1000 ppm host clock slew (e.g.
// chrony maxslewrate), settling into the 100 us window takes about 10 s, so
// 15 s provides margin while staying well within ICON's 60 s request timeout.
constexpr absl::Duration kPhaseAlignementTimeout = absl::Seconds(15);
// Default phase shift between FANUC communication loop and ICON control loop. A
// positive value means the ICON phase is later than FANUC phase.
constexpr absl::Duration kDefaultDesiredPhaseShift = absl::Microseconds(200);

// Margin used when checking the joint limits.
constexpr double kJointLimitCheckMargin = 1e-6;

constexpr double kPayloadEqualityThreshold = 1e-6;

// LINT.IfChange(proto_defaults)
// Delay inserted after each OPC-UA command (e.g. payload change or clearing
// faults, *not* robot control) since the result of the commands cannot be read.
// Defaults to 40ms. Default pulse width is 32 ms. So 40ms should be safe.
constexpr absl::Duration kDefaultOpcuaCommandDelay = absl::Milliseconds(40);
// The index of the program to start the stream motion program, i.e. the program
// name is then `PNS0003`.
constexpr std::uint32_t kDefaultStreamMotionRobotProgramId = 3;
// Forward of the default payload index in opcua_client.h.
constexpr FanucIndex kFanucDefaultPayloadIndex = kDefaultPayloadIndex;
// Cutoff frequency of the low-pass filter on the embedded force/torque
// estimate. 10 Hz attenuates arm vibration and the step-wise updates of the
// estimate while keeping contact transients.
constexpr double kDefaultEmbeddedForceTorqueLowpassCutoffHz = 10.0;
// LINT.ThenChange(//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/fanuc_config.proto:proto_defaults)
namespace {

constexpr absl::Time ToAbslTime(intrinsic::Time time) {
  return absl::UnixEpoch() + absl::FromChrono(time.time_since_epoch());
}

RealtimeStatusOr<absl::Time> RealtimeToMonotonic(absl::Time time) {
  struct timespec realtime_now, monotonic_now;
  if (clock_gettime(CLOCK_REALTIME, &realtime_now) != 0) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Failed to get realtime clock: ",
            intrinsic::icon::StrError(errno)));
  }
  if (clock_gettime(CLOCK_MONOTONIC, &monotonic_now) != 0) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::RealtimeStatus::StrCat(
            "Failed to get monotonic clock: ",
            intrinsic::icon::StrError(errno)));
  }
  const absl::Duration realtime_to_monotonic =
      absl::TimeFromTimespec(monotonic_now) -
      absl::TimeFromTimespec(realtime_now);
  return time + realtime_to_monotonic;
}

// Wrapped into a function so that we can easily switch between realtime and
// monotonic clock for the whole hardware module.
absl::Time Now() {
  static_assert(intrinsic::Clock::is_steady);
  // For a steady clock this is some date in the 70s. But we dont care about
  // that here.
  return ToAbslTime(intrinsic::Clock::now());
}

// Keep aligned with Now() function above.
bool UsingMonotonicClock() { return true; }

size_t DropPackagesUntilThreshold(
    intrinsic::RealtimeQueue<stream_motion::GeneralizedStatus>&
        telemetry_data_queue_,
    size_t threshold) {
  size_t packages_dropped = 0;
  while (telemetry_data_queue_.Size() > threshold) {
    (void)telemetry_data_queue_.reader()->Front();
    telemetry_data_queue_.reader()->DropFront();
    packages_dropped++;
  }
  return packages_dropped;
}

}  // namespace

absl::Status FanucHardwareModule::Init(
    intrinsic::icon::HardwareModuleInitContext& init_context) {
  INTRINSIC_ASSERT_NON_REALTIME();
  intrinsic::icon::HardwareInterfaceRegistry& interface_registry =
      init_context.GetInterfaceRegistry();
  const intrinsic::icon::ModuleConfig& config = init_context.GetModuleConfig();

  INTR_ASSIGN_OR_RETURN(
      fanuc_config_, config.GetConfig<::intrinsic_proto::icon::FanucConfig>());
  INTR_ASSIGN_OR_RETURN(cycle_duration_, config.GetControlPeriod());

  init_context.EnableCycleTimeMetrics(cycle_duration_,
                                      /*log_cycle_time_warnings=*/true);

  if (fanuc_config_.has_desired_cycle_phase_shift()) {
    INTR_ASSIGN_OR_RETURN(
        desired_phase_shift_,
        intrinsic::ToAbslDuration(fanuc_config_.desired_cycle_phase_shift()));
  } else {
    desired_phase_shift_ = kDefaultDesiredPhaseShift;
  }
  if (absl::AbsDuration(desired_phase_shift_) >= cycle_duration_) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Absolute desired_cycle_phase_shift(", desired_phase_shift_,
        ") must not be larger than the cycle duration (", cycle_duration_,
        ")"));
  }
  // Packet 205, which selects the embedded force sensor, only exists in the
  // auto-clamping protocol.
  embedded_force_torque_enabled_ = fanuc_config_.has_embedded_force_torque();
  if (embedded_force_torque_enabled_ &&
      fanuc_config_.stream_motion_protocol() !=
          intrinsic_proto::icon::FanucConfig::
              AUTO_CLAMPING_STREAM_MOTION_PROTOCOL) {
    return absl::InvalidArgumentError(
        "embedded_force_torque requires stream_motion_protocol "
        "AUTO_CLAMPING_STREAM_MOTION_PROTOCOL.");
  }
  const double ft_sample_rate_hz =
      1.0 / std::max(1e-6, absl::ToDoubleSeconds(cycle_duration_));
  const double ft_lowpass_cutoff_hz =
      fanuc_config_.embedded_force_torque().has_lowpass_cutoff_hz()
          ? fanuc_config_.embedded_force_torque().lowpass_cutoff_hz()
          : kDefaultEmbeddedForceTorqueLowpassCutoffHz;
  if (fanuc_config_.embedded_force_torque().has_lowpass_cutoff_hz()) {
    const double max_cutoff_hz =
        ForceTorqueProcessor::kMaxLowpassCutoffRatio * ft_sample_rate_hz;
    if (!std::isfinite(ft_lowpass_cutoff_hz) || ft_lowpass_cutoff_hz < 0.0 ||
        ft_lowpass_cutoff_hz >= max_cutoff_hz) {
      return absl::InvalidArgumentError(absl::StrCat(
          "embedded_force_torque.lowpass_cutoff_hz (", ft_lowpass_cutoff_hz,
          ") must be finite and in [0, ", max_cutoff_hz, ") Hz for a ",
          ft_sample_rate_hz, " Hz control loop."));
    }
  }

  command_packet_ = std::make_unique<stream_motion::GeneralizedCommand>();

  INTR_ASSIGN_OR_RETURN(
      joint_position_command_,
      interface_registry.AdvertiseStrictInterface<JointPositionCommand>(
          "joint_position_command", kDof));
  INTR_ASSIGN_OR_RETURN(
      joint_commanded_position_,
      interface_registry.AdvertiseMutableInterface<JointCommandedPosition>(
          "joint_commanded_position", kDof));
  INTR_ASSIGN_OR_RETURN(
      joint_position_state_,
      interface_registry.AdvertiseMutableInterface<JointPositionState>(
          "joint_position_state", kDof));
  INTR_ASSIGN_OR_RETURN(
      joint_velocity_state_,
      interface_registry.AdvertiseMutableInterface<JointVelocityState>(
          "joint_velocity_state", kDof));
  INTR_ASSIGN_OR_RETURN(
      system_joint_limits_,
      interface_registry.AdvertiseInterface<intrinsic_fbs::JointLimits>(
          "joint_system_limits", kDof));
  INTR_ASSIGN_OR_RETURN(
      payload_command_,
      interface_registry.AdvertiseInterface<intrinsic_fbs::PayloadCommand>(
          "payload_command"));
  INTR_ASSIGN_OR_RETURN(
      payload_state_,
      interface_registry.AdvertiseMutableInterface<intrinsic_fbs::PayloadState>(
          "payload_state"));
  INTR_ASSIGN_OR_RETURN(
      ft_command_,
      interface_registry.AdvertiseInterface<intrinsic_fbs::ForceTorqueCommand>(
          "force_torque_command"));
  INTR_ASSIGN_OR_RETURN(
      ft_status_,
      interface_registry
          .AdvertiseMutableInterface<intrinsic_fbs::ForceTorqueStatus>(
              "force_torque_status"));
  ft_processor_.ConfigureLowpass(ft_lowpass_cutoff_hz, ft_sample_rate_hz);
  ResetForceTorqueState();
  last_ft_command_updates_ = ft_command_.NumUpdates();
  if (embedded_force_torque_enabled_) {
    if (ft_processor_.lpf_enabled) {
      LOG(INFO) << "FANUC embedded F/T enabled with 2nd-order Butterworth LPF: "
                << "fc=" << ft_lowpass_cutoff_hz
                << " Hz at fs=" << ft_sample_rate_hz << " Hz.";
    } else {
      LOG(INFO) << "FANUC embedded F/T enabled with low-pass filtering "
                   "disabled (fs="
                << ft_sample_rate_hz << " Hz).";
    }
  }

  realtime_clock_ = config.GetRealtimeClock();
  stream_motion_communication_thread_options_ = config.GetIconThreadOptions();

  // Initialize velocities to zero, as we're currently not reading them.
  for (auto i = 0; i < kDof; ++i) {
    joint_velocity_state_->mutable_velocity()->Mutate(i, 0.0);
  }

  // Set timeout above max expected cycle jitter.
  const auto init_udp_timeout = cycle_duration_ * 1.5;

  // If not set externally, i.e. in tests, create motion client here.
  if (!motion_client_) {
    INTR_ASSIGN_OR_RETURN(
        motion_client_,
        stream_motion::StreamMotionClientFactory::Create(
            fanuc_config_.controller_ip(), configuration_.stream_motion_port,
            init_udp_timeout, fanuc_config_.stream_motion_protocol()));
  }
  LOG(INFO) << "Successfully initialized FANUC Stream Motion client.";
  INTR_ASSIGN_OR_RETURN(
      adio_manager_,
      motion_client_->CreateAdioManager(
          interface_registry, fanuc_config_,
          stream_motion::AdioCycleConfig{
              .cycle_duration = cycle_duration_,
              .buffer_size = static_cast<size_t>(kTelemetryBufferTarget)}));
  absl::Duration opcua_command_delay = kDefaultOpcuaCommandDelay;
  if (fanuc_config_.has_opcua_command_delay()) {
    INTR_ASSIGN_OR_RETURN(
        opcua_command_delay,
        intrinsic::ToAbslDuration(fanuc_config_.opcua_command_delay()));
  }
  FanucIndex payload_index = kFanucDefaultPayloadIndex;
  if (fanuc_config_.has_payload_update_config() &&
      fanuc_config_.payload_update_config().has_payload_index()) {
    payload_index =
        FanucIndex(fanuc_config_.payload_update_config().payload_index());
  }
  std::string user_input_signals_var_name =
      fanuc_config_.has_user_input_signals()
          ? std::string(fanuc_config_.user_input_signals())
          : std::string(kUserInputSignalsVarName);

  int16_t filter_length = fanuc_config_.automated_setup().has_filter_length()
                              ? fanuc_config_.automated_setup().filter_length()
                              : kDefaultFilterLength;
  INTR_ASSIGN_OR_RETURN(
      const auto control_box_version_string,
      FanucOpcuaClient::GetControlBoxVersionString(
          fanuc_config_.controller_ip(), configuration_.opcua_port));
  LOG(INFO) << "FANUC control box version: " << control_box_version_string;
  INTR_ASSIGN_OR_RETURN(
      const auto control_box_version,
      StringToFanucControlBoxVersion(control_box_version_string));
  control_box_version_ = control_box_version;
  INTR_ASSIGN_OR_RETURN((auto [system_variable_mappings, config_values]),
                        GetControlBoxConfigAndMappings(
                            control_box_version, payload_index,
                            user_input_signals_var_name, filter_length));

  INTR_RETURN_IF_ERROR(
      FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
          system_variable_mappings, config_values));
  INTR_ASSIGN_OR_RETURN(
      auto opcua_client,
      FanucOpcuaClient::Create(
          fanuc_config_.controller_ip(), opcua_command_delay, payload_index,
          system_variable_mappings, control_box_version.type,
          configuration_.opcua_port));
  opcua_client_ = std::make_unique<FanucOpcuaClient>(std::move(opcua_client));
  const auto stream_motion_program_index =
      fanuc_config_.has_stream_motion_program_index()
          ? fanuc_config_.stream_motion_program_index()
          : kDefaultStreamMotionRobotProgramId;
  const std::string ftp_username =
      fanuc_config_.automated_setup().has_ftp_username()
          ? fanuc_config_.automated_setup().ftp_username()
          : std::string();
  const std::string ftp_password =
      fanuc_config_.automated_setup().has_ftp_password()
          ? fanuc_config_.automated_setup().ftp_password()
          : std::string();

  auto verification_and_setup_manager =
      std::make_unique<FanucVerificationAndSetupManager>(
          control_box_version, *opcua_client_, fanuc_config_.controller_ip(),
          configuration_.ftp_port, ftp_username, ftp_password,
          FanucIndex(stream_motion_program_index), payload_index,
          cycle_duration_, config_values);
  // Give the OPC-UA command a bit of time trigger the UIs correctly.
  absl::SleepFor(absl::Milliseconds(1000));

  // Sometimes the Stream Motion task on FANUC side can get stuck. Stop the
  // running program just in case, which should stop also the Stream Motion
  // task.
  if (auto status = opcua_client_->StopProgram(); !status.ok()) {
    LOG(ERROR) << "Failed to stop program - continuing anyway: " << status;
  }

  // Stop communication and drop all status packets to ensure that the robot
  // only sends limit packages when reading the limits. The sending of status
  // packets could still be active on FANUC side from a previous hardware module
  // instance, which was not shutdown properly.
  INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->StopCommunication());
  absl::SleepFor(cycle_duration_ * 3);
  INTRINSIC_RT_RETURN_IF_ERROR(EmptyUdpQueue().status());

  // Try to negotiate controller software version if the controller supports it.
  if (motion_client_->ReadControllerCapabilities().ok()) {
    if (const auto version = motion_client_->GetVersion()) {
      LOG(INFO) << "Negotiated FANUC Stream Motion protocol version: "
                << static_cast<
                       std::underlying_type_t<stream_motion::ProtocolVersion>>(
                       *version);
    }
  } else {
    LOG(WARNING) << "Failed to read FANUC controller capabilities, using "
                    "default Stream Motion version.";
  }

  INTRINSIC_RT_ASSIGN_OR_RETURN(fanuc_limits_,
                                motion_client_->ReadLimits(kDof));

  LOG(INFO) << "Max Cartesian velocity: " << fanuc_limits_.max_tcp_speed
            << " m/s";
  // Always use the maximum payload limits.

  // Log the limits at max TCP speed.
  if (!fanuc_limits_.zero_payload_limits.empty()) {
    LOG(INFO) << "No payload Fanuc limits [rad]: "
              << intrinsic::ToProto(fanuc_limits_.zero_payload_limits.back());
  } else {
    LOG(ERROR) << "Failed to get no payload Fanuc limits.";
  }
  if (!fanuc_limits_.max_payload_limits.empty()) {
    LOG(INFO) << "Max payload Fanuc limits [rad]: "
              << intrinsic::ToProto(fanuc_limits_.max_payload_limits.back());
  } else {
    LOG(ERROR) << "Failed to get max payload Fanuc limits.";
  }

  absl::Duration remainder;
  const int buffer_size = 1.1 * absl::IDivDuration(fanuc_limits_.check_interval,
                                                   cycle_duration_, &remainder);
  position_command_buffer_ =
      std::make_unique<intrinsic::icon::JointPositionLogBuffer>(
          buffer_size, kDof, config.GetName());
  intrinsic::ThreadOptions monitoring_thread_options;
  monitoring_thread_options.SetName("async_monitor");
  if (config.GetIconThreadOptions().GetSchedulePolicy() == SCHED_FIFO) {
    // Apparently, communication on the non-rt cores via the same NIC as rt
    // communication can block rt communication severely (we observed
    // 1-3ms). Maybe the non-rt is holding the xmit_lock and gets unscheduled.
    // Setting the non-rt thread to a rt priority seems to solve the issue. But
    // we set it to a lower value than actual rt tasks, which usually need to
    // run quickly but do not take long.
    monitoring_thread_options.SetPriority(intrinsic::kLowRealtimePriority - 1)
        .SetSchedulePolicy(SCHED_FIFO);
  }
  INTR_ASSIGN_OR_RETURN(
      alarm_thread_,
      intrinsic::CreateThread(monitoring_thread_options,
                              [this](intrinsic::StopToken stop_token) {
                                NonRealtimeMonitoringThreadLoop(stop_token);
                              }));
  LOG(INFO) << "Successfully connected to FANUC OPC-UA server.";

  fanuc_limit_checker_ = std::make_unique<intrinsic::icon::JointLimitChecker>(
      cycle_duration_, kDof);

  icon_limit_checker_ = std::make_unique<intrinsic::icon::JointLimitChecker>(
      cycle_duration_, kDof);

  stream_motion_communication_thread_options_.SetName("fanuc_udp_com");

  INTRINSIC_RT_RETURN_IF_ERROR(EmptyUdpQueue().status());

  if (fanuc_config_.max_payload() < 0) {
    return absl::InvalidArgumentError(
        absl::StrCat("Max payload must not be negative, but is ",
                     fanuc_config_.max_payload()));
  } else if (fanuc_config_.max_payload() > 0) {
    max_payload_mass_kg_ = fanuc_config_.max_payload();
  } else {
    INTR_ASSIGN_OR_RETURN(max_payload_mass_kg_,
                          opcua_client_->GetMaxPayloadMass());
  }

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      system_limits_,
      stream_motion::SystemLimitsFromFanucLimits(
          fanuc_limits_.zero_payload_limits, fanuc_limits_.max_payload_limits,
          /*tcp_speed_ratio =*/1.0, /*payload_ratio =*/1.0));

  limit_provider_service_ =
      std::make_unique<intrinsic::icon::LimitProviderService>(
          fanuc_limits_, *max_payload_mass_kg_);
  init_context.RegisterGrpcService(*limit_provider_service_);

  verification_and_setup_service_ =
      std::make_unique<FanucVerificationAndSetupService>(
          std::move(verification_and_setup_manager),
          robot_control_box_setup_state_machine_);
  init_context.RegisterGrpcService(*verification_and_setup_service_);

  // If not set externally, i.e. in tests, create synchronizer here.
  if (!control_loop_synchronizer_) {
    control_loop_synchronizer_ = CreateControlLoopSynchronizer();
  }

  LOG(INFO) << "FANUC hardware module successfully initialized.";
  return absl::OkStatus();
}

absl::Status FanucHardwareModule::Prepare() {
  first_enabling_after_prepare_or_clear_faults_ = true;

  // There is an edge case, where we need to stop the program, i.e. when doing
  // the "automated setup" UO[1] turns off. Then we cannot select a program
  // without stopping it first.
  if (auto status = opcua_client_->StopProgram(); !status.ok()) {
    LOG(ERROR) << "Failed to stop program - continuing anyway: " << status;
  }
  // For the initialization of the GPIOs the teach pendant program can't be
  // running otherwise an error is returned.
  INTR_RETURN_IF_ERROR(motion_client_->InitializeIos());

  if (auto status = opcua_client_->SelectProgram(
          fanuc_config_.has_stream_motion_program_index()
              ? fanuc_config_.stream_motion_program_index()
              : kDefaultStreamMotionRobotProgramId);
      !status.ok()) {
    // We continue anyway, because this program is also selected during clear
    // faults. And we do not want to fail the hardware module hard, in case the
    // robot is not even turned on yet.
    LOG(ERROR) << "Failed to select stream motion program - continuing anyway: "
               << status;
  }

  // Join threads and reset state.
  control_loop_synchronizer_->StopAndReset();
  ResetForceTorqueState();
  INTR_RETURN_IF_ERROR(control_loop_synchronizer_->LaunchThreads());
  bool received_initial_packet = false;
  {
    const auto deadline = Now() + kCommunicationStartTimeout;
    INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->StartCommunication());
    communication_active_ = true;
    // Wait for first package to arrive. Otherwise, we will generate a new error
    // right away in `ReadStatus()` if no other hardware module delays the end
    // of the prepare phase.
    while (true) {
      std::optional<absl::Time> receive_time;
      if (auto status = control_loop_synchronizer_->ReadMotionStatus(
              intrinsic::icon::OkStatus(), receive_time);
          !status.ok()) {
        LOG_EVERY_N_SEC(WARNING, 3)
            << "Failed to read Stream Motion packet - will try again: "
            << status;
      }
      const auto age =
          Now() - absl::FromUnixNanos(udp_packet_received_ns_.load());
      if (age < absl::Milliseconds(100)) {
        received_initial_packet = true;
        break;
      }
      absl::SleepFor(absl::Milliseconds(100));
      if (Now() > deadline) {
        // We don't want to trigger a fatal fault of the hardware module. Maybe
        // the robot is just not fully booted yet.
        LOG(ERROR)
            << "Failed to receive first stream motion status packet within "
            << absl::FormatDuration(kCommunicationStartTimeout)
            << ". Is the Stream Motion interface running on the robot?";
        break;
      }
    }
  }

  if (embedded_force_torque_enabled_) {
    if (received_initial_packet) {
      LOG(INFO) << "Sending FANUC ForceSensorConfigurationSet (packet 205, "
                   "kEmbedded) while Stream Motion is active.";
      if (const auto status = motion_client_->ConfigureForceSensor(
              stream_motion::ForceSensorType::kEmbedded,
              stream_motion::ForceSensorReset::kDoNothing);
          !status.ok()) {
        LOG(WARNING) << "Failed to configure FANUC embedded force sensor: "
                     << status.message();
      }
    } else {
      ft_reconfigure_requested_.store(true, std::memory_order_release);
    }
  }

  LOG(INFO) << "FANUC hardware module successfully prepared.";

  return absl::OkStatus();
}

RealtimeStatus FanucHardwareModule::Activate() {
  INTRINSIC_RT_LOG(INFO) << "Activating fanuc hardware module";
  INTRINSIC_RT_ASSIGN_OR_RETURN(const auto status_packet, EmptyUdpQueue());
  if (status_packet.has_value()) {
    if (!telemetry_data_queue_.writer()->Insert(*status_packet)) {
      INTRINSIC_RT_LOG_THROTTLED(ERROR)
          << "Failed to insert status packet into queue.";
    }
  }
  const auto packages_dropped =
      DropPackagesUntilThreshold(telemetry_data_queue_, kTelemetryBufferTarget);
  INTRINSIC_RT_LOG(INFO) << "Dropped " << packages_dropped
                         << " packages during activation.";
  if (realtime_clock_) {
    INTRINSIC_RT_RETURN_IF_ERROR(realtime_clock_->Reset(cycle_duration_));
  }
  // From here, the sychronizer runs in RT mode and expects data from
  // StreamMotion to come in.
  INTRINSIC_RT_RETURN_IF_ERROR(control_loop_synchronizer_->Start());

  activated_ = true;
  return OkStatus();
}

RealtimeStatus FanucHardwareModule::Deactivate() {
  INTRINSIC_RT_LOG(INFO) << "Deactivating fanuc hardware module";
  activated_ = false;
  communication_active_ = false;
  motion_enabled_ = false;
  control_loop_synchronizer_->StopAndReset();
  DropPackagesUntilThreshold(telemetry_data_queue_, 0);
  if (auto status = motion_client_->StopCommunication(); !status.ok()) {
    INTRINSIC_RT_LOG(ERROR)
        << "Failed to stop stream motion communication: " << status.message();
  }
  return OkStatus();
}

absl::Status FanucHardwareModule::MaybeSetPayloadAndStartProgram() {
  // Set payload if it was commanded.
  std::optional<intrinsic::RobotPayloadBase> full_payload;
  INTR_RETURN_IF_ERROR(
      intrinsic::icon::CopyTo(*payload_command_->full_payload(), full_payload));

  if (full_payload.has_value()) {
    if (!max_payload_mass_kg_.has_value()) {
      return absl::InternalError(
          "Max payload mass is not set. Please call `Init()` first.");
    }
    if (full_payload->mass() > *max_payload_mass_kg_) {
      return absl::InvalidArgumentError(
          absl::StrCat("Payload mass (", full_payload->mass(),
                       " kg) exceeds robot maximum payload (",
                       *max_payload_mass_kg_, " kg)."));
    }
  }

  // Validate payload ratio and compute updated limits before mutating the
  // controller or starting the teach pendant program so an invalid payload
  // never leaves controller state partially modified.
  const double payload_ratio =
      (full_payload.has_value() && max_payload_mass_kg_.has_value())
          ? full_payload->mass() / *max_payload_mass_kg_
          : 1.0;
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      intrinsic::JointLimits updated_system_limits,
      stream_motion::SystemLimitsFromFanucLimits(
          fanuc_limits_.zero_payload_limits, fanuc_limits_.max_payload_limits,
          /*tcp_speed_ratio=*/1.0, payload_ratio));

  if (full_payload.has_value()) {
    LOG(INFO) << "Setting payload to " << *full_payload;
    INTR_RETURN_IF_ERROR(opcua_client_->SetPayload(*full_payload));
    // To apply the payload, we need to call `PAYLOAD[X]` in the teach pendant
    // program. To do so we stop and start the program.
    INTR_RETURN_IF_ERROR(opcua_client_->StopProgram());
    // Give the OPC-UA command a bit of time trigger the UIs correctly and to
    // stop the program.
    absl::SleepFor(absl::Milliseconds(200));
    INTR_RETURN_IF_ERROR(opcua_client_->StartProgram(
        fanuc_config_.has_stream_motion_program_index()
            ? fanuc_config_.stream_motion_program_index()
            : kDefaultStreamMotionRobotProgramId));

    INTR_RETURN_IF_ERROR(opcua_client_->CheckPayloadIndex());
    INTR_ASSIGN_OR_RETURN(auto received_payload, opcua_client_->GetPayload());
    if (!received_payload.IsApprox(*full_payload, kPayloadEqualityThreshold)) {
      std::stringstream ss;
      ss << "Confirmation of payload failed. Expected:\n"
         << *full_payload << " Received:\n"
         << received_payload;
      std::string full_payload_str = ss.str();
      return absl::InternalError(ss.str());
    }
  } else {
    const auto received_payload = opcua_client_->GetPayload();
    if (received_payload.ok()) {
      LOG(INFO) << "Not setting custom payload. Using payload configured on "
                   "robot controller: "
                << *received_payload;
    } else {
      LOG(INFO) << "Not setting custom payload. Using payload configured on "
                   "robot controller.";
    }
    INTR_RETURN_IF_ERROR(opcua_client_->StartProgram(
        fanuc_config_.has_stream_motion_program_index()
            ? fanuc_config_.stream_motion_program_index()
            : kDefaultStreamMotionRobotProgramId));
  }
  // Copy the commanded payload to the state. If no payload was commanded, it
  // is nullopt.
  INTR_RETURN_IF_ERROR(intrinsic_fbs::CopyTo(
      full_payload, *payload_state_->mutable_full_payload()));
  system_limits_ = std::move(updated_system_limits);
  return absl::OkStatus();
}

absl::Status FanucHardwareModule::EnableMotion() {
  // Only verify and setup the configuration on the first enabling after prepare
  // or clear faults since it would slow down setting a new payload and is not
  // needed if there was no fault.
  if (first_enabling_after_prepare_or_clear_faults_) {
    INTR_RETURN_IF_ERROR(VerifyAndSetupConfiguration());
    first_enabling_after_prepare_or_clear_faults_ = false;
  }

  INTR_RETURN_IF_ERROR(MaybeSetPayloadAndStartProgram());

  // Wait for FANUC to report 'ready' via stream motion interface. Otherwise,
  // ReadStatus() will fail due to its check for 'ready'.
  const auto enable_timeout = absl::Seconds(3);
  const auto deadline = Now() + enable_timeout;
  robot_ready_to_receive_commands_ = false;
  while (!robot_ready_to_receive_commands_) {
    if (Now() > deadline) {
      return absl::DeadlineExceededError(absl::StrCat(
          "Robot did not become 'ready' within ", enable_timeout,
          ". Check that the FANUC program is at 'IBGN' start and in 'running' "
          "state. This can e.g. be caused by 'STEP' mode, or a "
          "wrong 'IO' configuration."));
    }
    absl::SleepFor(absl::Milliseconds(100));
  }

  // Store the currently command active on the FANUC controller.
  INTR_RETURN_IF_ERROR(UpdateCommandJointPositions());

  // Let the RT loops settle for a moment so that they are ready
  // for sending control commands without hindering each other.
  if (configuration_.wait_for_phase_alignment) {
    INTR_RETURN_IF_ERROR(control_loop_synchronizer_->WaitForPhaseShiftAlignment(
        kPhaseAlignmentPrecision, kPhaseAlignementTimeout));
  }
  return absl::OkStatus();
}

intrinsic::icon::RealtimeStatus FanucHardwareModule::Enabled() {
  INTRINSIC_RT_LOG(INFO) << "Enabling motion on fanuc hardware module";

  // Can't be called in EnableMotion() as otherwise the state machine stays in
  // enabled even if another hardware module fails to transition.
  if (!robot_control_box_setup_state_machine_.TransitionTo(
          intrinsic::icon::RobotControlBoxSetupStateMachine::State::
              MOTION_ENABLED)) {
    INTRINSIC_RT_LOG(ERROR)
        << "Failed to switch motion state machine to motion enabled state!";
    return intrinsic::icon::FailedPreconditionError(
        "Cannot enable while verification and setup is running.");
  }

  // Reset the limit checker because between disable and enable the command is
  // not consistent.
  fanuc_limit_checker_->Reset();
  icon_limit_checker_->Reset();

  motion_enabled_ = true;
  // Restore state in case `Disabled()` was called before.
  command_packet_->is_last_command = false;
  command_packet_->do_motion_control = true;

  // Copy the commanded joint positions from the FANUC controller into the HWM
  // shared memory interface..
  intrinsic::InvalidUntilSet<JointPositionArray>* joint_commanded_position;
  // Reading is OK without mutex because we are only reading from the RT
  // lockstep.
  if (!ABSL_TS_UNCHECKED_READ(active_position_command_buffer_)
           .GetActiveBuffer(&joint_commanded_position)) {
    return intrinsic::icon::InternalError(
        "No position command available to use as initial command.");
  }
  if (joint_commanded_position->has_value()) {
    if (joint_commanded_position->value().size() < kDof) {
      return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
          "Joint position command size  is ",
          joint_commanded_position->value().size(), ", but must be >= ", kDof));
    }
    for (size_t i = 0; i < kDof; ++i) {
      joint_commanded_position_->mutable_position()->Mutate(
          i, (**joint_commanded_position)[i]);
    }
  } else {
    return intrinsic::icon::InternalError(
        "No position command available to use as initial command.");
  }
  cycles_until_checking_for_stale_data_ = kCyclesUntilCheckingForStaleData;
  adio_manager_->UpdateAllBlockTimestamps();

  return OkStatus();
}

intrinsic::icon::RealtimeStatus FanucHardwareModule::SendLastPacket() {
  // Gracefully stop the stream motion interface. Otherwise, the Stream Motion
  // interface will report an "MOTN-603: Receiving interval over" error.
  command_packet_->is_last_command = true;
  INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->WriteCommand(*command_packet_));
  return OkStatus();
}

absl::Status FanucHardwareModule::UpdateCommandJointPositions() {
  auto read_command_position_over_opcua =
      [this]() -> absl::StatusOr<JointPositionArray> {
    // The OPC UA client does not return the extended axes. We therefore have to
    // copy the values over. The extended axes will be reported as zero.
    INTR_ASSIGN_OR_RETURN(
        const auto commanded_joint_positions_without_extended_axes,
        opcua_client_->CommandedJointPositions());
    JointPositionArray commanded_joint_positions{};
    if (commanded_joint_positions_without_extended_axes.size() < kDof) {
      return absl::InternalError(
          absl::StrCat("Command joint positions over OPC UA (",
                       commanded_joint_positions_without_extended_axes.size(),
                       ") is smaller than required DOF (", kDof, ")"));
    }
    if (commanded_joint_positions_without_extended_axes.size() >
        commanded_joint_positions.size()) {
      return absl::InternalError(
          absl::StrCat("Command joint positions over OPC UA (",
                       commanded_joint_positions_without_extended_axes.size(),
                       ") is larger than provided buffer (",
                       commanded_joint_positions.size(), ")"));
    }
    std::copy_n(commanded_joint_positions_without_extended_axes.data(),
                commanded_joint_positions_without_extended_axes.size(),
                commanded_joint_positions.begin());
    return commanded_joint_positions;
  };

  if (communication_active_) {
    // When the Stream Motion communication is running, we update the robot
    // position over Stream Motion in case the Stream Motion version supports
    // it. Otherwise we fall back to OPC UA.
    const auto current_command_position_or =
        motion_client_->ReadCurrentCommandPosition(
            kReadCurrentCommandPositionTimeout);

    if (current_command_position_or.ok()) {
      return active_position_command_buffer_.UpdateBuffer(
          current_command_position_or.value().joint_angles);
    }
    if (!absl::IsUnimplemented(current_command_position_or.status())) {
      return current_command_position_or.status();
    }
  }
  INTR_ASSIGN_OR_RETURN(const auto current_command_position,
                        read_command_position_over_opcua());
  return active_position_command_buffer_.UpdateBuffer(current_command_position);
}

void FanucHardwareModule::UpdateInspectionData(
    bool previous_motion_enabled,
    intrinsic::InvalidUntilSet<
        intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>&
        current_alarm_state,
    std::vector<FanucOpcuaClient::Alarm>& active_alarms) {
  const auto active_alarms_or =
      opcua_client_->GetActiveAlarms(previous_motion_enabled);
  if (active_alarms_or.ok() && !active_alarms_or->empty()) {
    current_alarm_state =
        absl::string_view(active_alarms_or->front().description);
    active_alarms = *active_alarms_or;
  } else if (!active_alarms_or.ok()) {
    // If we cannot get the active alarms, we use the error message as
    // alarm state.
    current_alarm_state =
        absl::string_view(active_alarms_or.status().message());
    active_alarms.push_back(FanucOpcuaClient::Alarm{
        .description = std::string(active_alarms_or.status().message())});
  }

  bool is_estop_active = false;
  if (const auto estop = opcua_client_->IsEmergencyStopActive(); estop.ok()) {
    is_estop_active = *estop;
  }

  intrinsic_proto::icon::ModeOfSafeOperation mode =
      intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_UNKNOWN;
  if (const auto mode_or = opcua_client_->GetOperationMode(); mode_or.ok()) {
    mode = *mode_or;
  }

  intrinsic::RobotPayload payload;
  if (auto payload_or = opcua_client_->GetPayload(); payload_or.ok()) {
    payload = *payload_or;
  }

  absl::Duration uptime = absl::ZeroDuration();
  absl::Time last_uptime_update_time = absl::InfinitePast();
  if (control_box_version_.has_value()) {
    if (auto resolution = UptimeResolution(control_box_version_->type);
        resolution.ok()) {
      if (auto uptime_or = opcua_client_->GetRobotControlBoxUptime(*resolution);
          uptime_or.ok()) {
        uptime = *uptime_or;
        last_uptime_update_time = Now();
      }
    }
  }

  {
    absl::MutexLock lock(&inspection_data_mutex_);
    inspection_data_.alarms = active_alarms;
    inspection_data_.is_connected = opcua_client_->IsConnected();
    inspection_data_.is_estop_active = is_estop_active;
    inspection_data_.operation_mode = mode;
    inspection_data_.payload = payload;
    if (last_uptime_update_time != absl::InfinitePast()) {
      inspection_data_.uptime = uptime;
      inspection_data_.last_uptime_update_time = last_uptime_update_time;
    }
    if (max_payload_mass_kg_.has_value()) {
      inspection_data_.max_payload_kg = *max_payload_mass_kg_;
    }
  }
}

intrinsic::icon::RealtimeStatus FanucHardwareModule::Disabled() {
  auto cleanup = absl::MakeCleanup([&] {
    // This has to be called from here as DisableMotion() will not be called
    // on emergency stop.
    if (!robot_control_box_setup_state_machine_.TransitionTo(
            intrinsic::icon::RobotControlBoxSetupStateMachine::State::IDLE)) {
      INTRINSIC_RT_LOG(ERROR)
          << "Failed to switch motion state machine to idle state!";
    }
  });
  cycles_until_checking_for_stale_data_.reset();
  motion_enabled_ = false;
  INTRINSIC_RT_LOG(INFO) << "Disabling motion on fanuc hardware module";
  // We must sent the "last command" here in `Disabled()` (i.e. as part of the
  // RT cycle) since sending it in `DisableMotion()` (which is called in the non
  // realtime context) might be too late.
  return SendLastPacket();
}

absl::Status FanucHardwareModule::DisableMotion() {
  // TODO(b/384008797): Give the robot some time to settle. Otherwise, the
  // robot might fault with jerk limit violation if we disable and enable motion
  // right away. Can be removed once the stop action finishes after
  // IsSettled is true.
  absl::SleepFor(absl::Seconds(0.1));
  return absl::OkStatus();
}

absl::Status FanucHardwareModule::ClearFaults() {
  // During first setup and potentially also other cases, there will probably be
  // some fault on the teach pendant. Therefore, we can not setup during
  // EnableMotion() and need to do it here when the user calls `ClearFaults()`
  // from the frontend.
  if (fanuc_config_.has_automated_setup() &&
      fanuc_config_.automated_setup().mode() ==
          intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
              AUTOMATED_SETUP) {
    return VerifyAndSetupConfiguration();
  }

  first_enabling_after_prepare_or_clear_faults_ = true;
  constexpr absl::Duration kClearFaultsTimeout = absl::Seconds(10);
  const auto deadline = Now() + kClearFaultsTimeout;

  // Wait 2 cycles. Otherwise, FANUC can fault with velocity limit violation
  // if the robot was just moving.
  absl::SleepFor(cycle_duration_ * 2);

  // If we have not received a UDP packet in 100ms, we should restart the
  // communication. This likely means that the robot was rebooted.
  const auto kMaxTimeSinceUdpPacket = absl::Seconds(0.1);
  if (Now() - absl::FromUnixNanos(udp_packet_received_ns_) >
      kMaxTimeSinceUdpPacket) {
    LOG(INFO) << "No UDP packet received in " << kMaxTimeSinceUdpPacket
              << ". Restarting stream motion communication.";
    INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->StartCommunication());
  }
  if (embedded_force_torque_enabled_) {
    // Trigger packet 205 on the first non-embedded packet 204 in ReadStatus()
    // instead of sleeping blindly after StartCommunication(), and reset the
    // idle retry budget after a prior fault.
    ft_reconfigure_requested_.store(true, std::memory_order_release);
  }
  auto program_to_select = fanuc_config_.has_stream_motion_program_index()
                               ? fanuc_config_.stream_motion_program_index()
                               : kDefaultStreamMotionRobotProgramId;
  if (auto status = opcua_client_->SelectProgram(program_to_select);
      !status.ok()) {
    // If we failed to select the program, we should stop the program and try
    // again since there are edge cases where it is required to stop the program
    // first. But we do not want to do it every time since it will cause a
    // delay.
    INTR_RETURN_IF_ERROR(opcua_client_->StopProgram());
    INTR_RETURN_IF_ERROR(opcua_client_->SelectProgram(program_to_select));
  }
  // Give the OPC-UA command a bit of time trigger the UIs correctly.
  absl::SleepFor(absl::Milliseconds(200));

  absl::StatusOr<std::vector<FanucOpcuaClient::Alarm>> active_alarms;
  size_t attempts = 0;
  do {
    // Clear faults and then check the status if status is ok or we have
    // reached the maximum number of retries.
    INTR_RETURN_IF_ERROR(opcua_client_->ClearFaults());
    absl::SleepFor(absl::Milliseconds(500));
    active_alarms = opcua_client_->GetActiveAlarms();
    if ((!active_alarms.ok() || !active_alarms->empty()) && Now() > deadline) {
      std::string active_alarms_str =
          active_alarms.ok()
              ? absl::StrJoin(*active_alarms, "; ",
                              [](std::string* s, const auto& alarm) {
                                *s += alarm.description;
                              })
              : active_alarms.status().ToString();
      return absl::InternalError(absl::StrCat("Failed to clear faults in ",
                                              kClearFaultsTimeout, ": ",
                                              active_alarms_str));
    }
    attempts++;
    LOG_IF_EVERY_N_SEC(INFO, !active_alarms.ok(), 5)
        << "Faults not cleared yet, trying again..";
  } while (!active_alarms.ok());
  LOG(INFO) << "Cleared faults after " << attempts << " attempts.";
  // Give it some time to enable the drives
  absl::SleepFor(absl::Seconds(1));
  // Stop the program in case it is running. Otherwise, we cannot start the
  // program again.
  INTR_RETURN_IF_ERROR(opcua_client_->StopProgram());
  // Fanuc needs some time to stop the program.
  absl::SleepFor(absl::Milliseconds(200));

  return current_alarm_state_buffer_.UpdateBuffer(std::nullopt);
}

absl::Status FanucHardwareModule::Shutdown() {
  if (communication_active_) {
    LOG(INFO) << "StreamMotion communication still active. Sending packet with "
                 "last-command flag.";
    if (auto status = SendLastPacket(); !status.ok()) {
      LOG(ERROR) << "Failed to send last packet: " << status;
    }
  }
  // Request stop and join the alarm thread.
  alarm_thread_ = {};
  const auto control_loop_synchronizer = control_loop_synchronizer_;
  if (control_loop_synchronizer) {
    control_loop_synchronizer->StopAndReset();
  }
  if (motion_client_) {
    INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->StopCommunication());
  }
  communication_active_ = false;
  ResetForceTorqueState();
  return OkStatus();
}

void FanucHardwareModule::ResetForceTorqueState() {
  ft_processor_.Reset();
  ft_reconfigure_cooldown_cycles_ = 0;
  ft_reconfigure_attempts_ = 0;
  ft_reconfigure_requested_.store(false, std::memory_order_release);
  embedded_force_torque_active_.store(false, std::memory_order_relaxed);
  force_sensor_type_.store(0, std::memory_order_relaxed);
  last_logged_force_sensor_type_.reset();
  if (*ft_status_ != nullptr) {
    ft_status_->mutable_wrench()->mutate_x(0.0);
    ft_status_->mutable_wrench()->mutate_y(0.0);
    ft_status_->mutable_wrench()->mutate_z(0.0);
    ft_status_->mutable_wrench()->mutate_rx(0.0);
    ft_status_->mutable_wrench()->mutate_ry(0.0);
    ft_status_->mutable_wrench()->mutate_rz(0.0);
    ft_status_->mutate_enabled(false);
    ft_status_->mutate_retare_completed(true);
    ft_status_->mutate_status_code(intrinsic_fbs::ForceSensorStatusCode::Ok);
    ft_status_->mutate_raw_status_code(0);
    ft_status_.UpdatedAt(intrinsic::Clock::now());
  }
}

void FanucHardwareModule::ProcessForceTorqueCommand() {
  const int64_t num_updates = ft_command_.NumUpdates();
  if (num_updates == last_ft_command_updates_) {
    return;
  }
  last_ft_command_updates_ = num_updates;
  if (ft_command_->retare() && !ft_processor_.taring_in_progress) {
    // Average in software instead of sending packet 205
    // ForceSensorReset::kReset: ICON's ForceTorqueCommand specifies
    // num_taring_cycles and waits on retare_completed, neither of which the
    // controller's fire-and-forget reset provides.
    const int32_t cycles =
        std::max<int32_t>(1, ft_command_->num_taring_cycles());
    ft_processor_.StartTare(cycles);
    ft_status_->mutate_retare_completed(false);
    ft_status_.UpdatedAt(intrinsic::Clock::now());
    INTRINSIC_RT_LOG(INFO) << "FANUC embedded F/T software tare started ("
                           << cycles << " cycles).";
  }
}

void FanucHardwareModule::UpdateForceTorqueStatus(
    const stream_motion::GeneralizedStatus& status_packet) {
  if (!status_packet.end_effector_force.has_value() ||
      !status_packet.end_effector_torque.has_value()) {
    if (embedded_force_torque_enabled_) {
      embedded_force_torque_active_.store(false, std::memory_order_relaxed);
      ft_processor_.ResetFilter();
      ft_status_->mutate_enabled(false);
      ft_status_->mutate_retare_completed(!ft_processor_.taring_in_progress);
      ft_status_->mutate_status_code(
          intrinsic_fbs::ForceSensorStatusCode::GenericError);
      ft_status_->mutate_raw_status_code(0);
      ft_status_.UpdatedAt(intrinsic::Clock::now());
      INTRINSIC_RT_LOG_THROTTLED(ERROR)
          << "FANUC embedded F/T is enabled, but Stream Motion status packets "
             "lack force/torque fields (requires protocol version 4 / packet "
             "204).";
    }
    return;
  }
  const auto& force = *status_packet.end_effector_force;
  const auto& torque = *status_packet.end_effector_torque;
  const bool sensor_selected = status_packet.force_sensor_type.has_value() &&
                               (*status_packet.force_sensor_type ==
                                stream_motion::ForceSensorType::kEmbedded);
  const uint32_t raw_sensor_type =
      status_packet.force_sensor_type.has_value()
          ? static_cast<uint32_t>(*status_packet.force_sensor_type)
          : 0u;
  force_sensor_type_.store(raw_sensor_type, std::memory_order_relaxed);

  if (sensor_selected) {
    if (ft_reconfigure_requested_.exchange(false, std::memory_order_acq_rel)) {
      ft_processor_.CancelTare();
    }
    ft_reconfigure_cooldown_cycles_ = 0;
    ft_reconfigure_attempts_ = 0;
    const bool finite_reading =
        std::isfinite(force[0]) && std::isfinite(force[1]) &&
        std::isfinite(force[2]) && std::isfinite(torque[0]) &&
        std::isfinite(torque[1]) && std::isfinite(torque[2]);
    if (!finite_reading) {
      embedded_force_torque_active_.store(false, std::memory_order_relaxed);
      ft_processor_.ResetFilter();
      ft_status_->mutate_enabled(false);
      ft_status_->mutate_retare_completed(!ft_processor_.taring_in_progress);
      ft_status_->mutate_status_code(
          embedded_force_torque_enabled_
              ? intrinsic_fbs::ForceSensorStatusCode::GenericError
              : intrinsic_fbs::ForceSensorStatusCode::Ok);
      ft_status_->mutate_raw_status_code(static_cast<int32_t>(raw_sensor_type));
      ft_status_.UpdatedAt(intrinsic::Clock::now());
      INTRINSIC_RT_LOG_THROTTLED(WARNING)
          << "Ignoring non-finite FANUC force/torque reading in packet 204.";
      return;
    }
    embedded_force_torque_active_.store(true, std::memory_order_relaxed);
    const bool was_taring = ft_processor_.taring_in_progress;
    const intrinsic::eigenmath::Vector6d wrench =
        ft_processor_.ProcessReading(force, torque);
    ft_status_->mutable_wrench()->mutate_x(wrench[0]);
    ft_status_->mutable_wrench()->mutate_y(wrench[1]);
    ft_status_->mutable_wrench()->mutate_z(wrench[2]);
    ft_status_->mutable_wrench()->mutate_rx(wrench[3]);
    ft_status_->mutable_wrench()->mutate_ry(wrench[4]);
    ft_status_->mutable_wrench()->mutate_rz(wrench[5]);
    ft_status_->mutate_enabled(true);
    ft_status_->mutate_retare_completed(!ft_processor_.taring_in_progress);
    ft_status_->mutate_status_code(intrinsic_fbs::ForceSensorStatusCode::Ok);
    ft_status_->mutate_raw_status_code(static_cast<int32_t>(raw_sensor_type));
    ft_status_.UpdatedAt(intrinsic::Clock::now());
    if (was_taring && !ft_processor_.taring_in_progress) {
      INTRINSIC_RT_LOG(INFO)
          << "FANUC embedded F/T software tare completed: offset F=["
          << ft_processor_.tare_offset[0] << ", "
          << ft_processor_.tare_offset[1] << ", "
          << ft_processor_.tare_offset[2] << "] T=["
          << ft_processor_.tare_offset[3] << ", "
          << ft_processor_.tare_offset[4] << ", "
          << ft_processor_.tare_offset[5] << "]";
    }
  } else {
    embedded_force_torque_active_.store(false, std::memory_order_relaxed);
    bool idle_config_failed = false;
    if (!motion_enabled_ && embedded_force_torque_enabled_) {
      if (ft_reconfigure_requested_.exchange(false,
                                             std::memory_order_acq_rel)) {
        ft_reconfigure_cooldown_cycles_ = 0;
        ft_reconfigure_attempts_ = 0;
        ft_processor_.CancelTare();
      }
      if (ft_reconfigure_cooldown_cycles_ > 0) {
        --ft_reconfigure_cooldown_cycles_;
      } else if (ft_reconfigure_attempts_ < kMaxIdleFtReconfigureAttempts) {
        if (const auto status = motion_client_->ConfigureForceSensor(
                stream_motion::ForceSensorType::kEmbedded,
                stream_motion::ForceSensorReset::kDoNothing);
            !status.ok()) {
          INTRINSIC_RT_LOG_THROTTLED(WARNING)
              << "Failed to re-send packet 205 (kEmbedded): "
              << status.message();
        }
        ++ft_reconfigure_attempts_;
        ft_reconfigure_cooldown_cycles_ = kFtReconfigureCooldownCycles;
      } else {
        idle_config_failed = true;
      }
    }
    if (idle_config_failed) {
      INTRINSIC_RT_LOG_THROTTLED(ERROR)
          << "FANUC embedded F/T did not activate after "
          << kMaxIdleFtReconfigureAttempts
          << " packet 205 attempts (packet 204 force_sensor_type="
          << raw_sensor_type << ").";
    }
    ft_processor_.ResetFilter();
    ft_status_->mutate_enabled(false);
    ft_status_->mutate_retare_completed(!ft_processor_.taring_in_progress);
    // Only report an error if the embedded sensor was requested.
    ft_status_->mutate_status_code(
        embedded_force_torque_enabled_ &&
                (motion_enabled_ || idle_config_failed)
            ? intrinsic_fbs::ForceSensorStatusCode::GenericError
            : intrinsic_fbs::ForceSensorStatusCode::Ok);
    ft_status_->mutate_raw_status_code(static_cast<int32_t>(raw_sensor_type));
    ft_status_.UpdatedAt(intrinsic::Clock::now());
  }

  if (last_logged_force_sensor_type_ != raw_sensor_type) {
    last_logged_force_sensor_type_ = raw_sensor_type;
    INTRINSIC_RT_LOG(INFO) << "FANUC packet 204 F/T state: sensor_type="
                           << raw_sensor_type << " enabled=" << sensor_selected
                           << " F=[" << force[0] << ", " << force[1] << ", "
                           << force[2] << "] T=[" << torque[0] << ", "
                           << torque[1] << ", " << torque[2] << "]";
  }
}

RealtimeStatus FanucHardwareModule::ApplyCommand() {
  const absl::Time start_time =
      absl::Now();  // Here we need the wall clock time.
  auto cleanup_in_error_case =
      absl::MakeCleanup([&] { motion_enabled_ = false; });

  ProcessForceTorqueCommand();

  // Do not command a position if the command was not updated this cycle.
  INTRINSIC_RT_ASSIGN_OR_RETURN(const auto joint_position_command,
                                joint_position_command_.Value());
  // Store the new command in the active command status.
  {
    INTRINSIC_RT_RETURN_IF_ERROR(intrinsic_fbs::CopyFbsVector(
        *joint_position_command->position(),
        *joint_commanded_position_->mutable_position()));
    INTRINSIC_RT_RETURN_IF_ERROR(intrinsic_fbs::CopyFbsVector(
        *joint_position_command->velocity_feedforward(),
        *joint_commanded_position_->mutable_velocity_feedforward()));
    INTRINSIC_RT_RETURN_IF_ERROR(intrinsic_fbs::CopyFbsVector(
        *joint_position_command->acceleration_feedforward(),
        *joint_commanded_position_->mutable_acceleration_feedforward()));
  }

  for (int i = 0; i < kDof; ++i) {
    command_packet_->command.at(i) = joint_position_command->position()->Get(i);
  }

  // system_limits are written by the arm part in apply command, in principle
  // they could change at runtime (this feature is unused). We need to read them
  // here every cycle to ensure that the limits are always valid.
  INTRINSIC_RT_RETURN_IF_ERROR(
      intrinsic::icon::CopyTo(**system_joint_limits_, icon_system_limits_));

  // Fail if the system limits used in ICON are not within the maximum system
  // limits. This means that the hardware module is not configured correctly.
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      intrinsic::LimitCheckResult result,
      intrinsic::IsWithinLimits(icon_system_limits_, system_limits_,
                                kJointLimitCheckMargin));
  if (!result) {
    return intrinsic::icon::InternalError(
        intrinsic::icon::FixedStrCat<
            intrinsic::icon::RealtimeStatus::kMaxMessageLength>(
            "Active system limits are not in expected range:",
            intrinsic::ToFixedString(result)));
  }

  // Only log a warning if the position command is outside the system limits.
  // In some cases the robot might accept small violations.
  RealtimeStatus limit_check_status = icon_limit_checker_->Check(
      *joint_position_command->position(), system_limits_);
  if (!limit_check_status.ok()) {
    INTRINSIC_RT_LOG(ERROR) << "Limit violation in ICON position command: "
                            << limit_check_status.message();
  }

  if (RealtimeStatus status = position_command_buffer_->Insert(
          start_time, *joint_position_command->position(),
          *joint_position_state_->position());
      !status.ok()) {
    // This is expected to happen while the log buffer is logged to the cloud.
    // That only happens after an error on the robot controller, so no relevant
    // commands are lost.
    INTRINSIC_RT_LOG_THROTTLED(WARNING)
        << "Failed to insert position command into log buffer: "
        << status.message();
  }

  INTRINSIC_RT_RETURN_IF_ERROR(motion_client_->WriteCommand(*command_packet_));

  std::move(cleanup_in_error_case).Cancel();
  return OkStatus();
}

RealtimeStatus FanucHardwareModule::InspectPacket(
    const stream_motion::GeneralizedStatus& packet,
    const intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus>&
        previous_packet,
    bool motion_enabled, absl::Duration cycle_duration) {
  if (motion_enabled) {
    // TODO(b/527757076): Expose contact stop as safety status.
    // If the robot is in collaborative mode, triggering contact stop will just
    // pause the robot. In this state the robot will report that it is not
    // accepting command packets. The resulting warnings (such as `'SYST-320
    // Contact force exceeds limit`) can't be read out through the alarms with
    // OPC UA. Currently we are not able to handle this state and therefore
    // fault with a descriptive error message.
    //
    // The controller can be configured to elevate the contact stop warnings  to
    // errors which can then be read out as regular alarms irrespective of the
    // Stream Motion version. This can be done by overriding the error settings
    // using the `Error Severity Table` on the FANUC controller. For this go to
    // `MENU -> SETUP -> Error Table` and configure an `FCode` of `24` and an
    // `ECode` corresponding to the `SYST` number (e.g. `320`) and elevate its
    // severity to `STOP`.
    if (packet.contact_stop_status.has_value()) {
      if (*packet.contact_stop_status ==
          stream_motion::ContactStopStatus::kStop) {
        return intrinsic::icon::FailedPreconditionError(
            "FANUC reports 'contact stop'");
      }
      if (*packet.contact_stop_status ==
          stream_motion::ContactStopStatus::kEscape) {
        return intrinsic::icon::FailedPreconditionError(
            "FANUC reports 'contact escape'");
      }
    }

    if (packet.robot_status.has_value() && packet.robot_status->IsError()) {
      // The teach pendant can be enabled without the robot being in error. We
      // therefore ignore it.

      if (packet.robot_status->IsEmergencyStopped()) {
        return intrinsic::icon::FailedPreconditionError(
            "FANUC reports 'emergency stop'");
      }
      return intrinsic::icon::FailedPreconditionError(
          "FANUC reports 'robot error'");
    }

    if (!packet.status.IsSystemReady()) {
      return intrinsic::icon::FailedPreconditionError(
          "FANUC reports 'not ready'");
    }

    if (!packet.status.IsWaitingForCommandPacket()) {
      return intrinsic::icon::FailedPreconditionError(
          "FANUC reports 'not ready to receive commands'");
    }
  }

  return OkStatus();
}

RealtimeStatus FanucHardwareModule::ReadStatus() {
  if (fanuc_config_.has_automated_setup() &&
      fanuc_config_.automated_setup().mode() ==
          intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
              AUTOMATED_SETUP) {
    // If we are in setup mode, we do not want to read the status packet and we
    // do not want to report any other errors since EnableMotion() will fail
    // anyway with an actionable error message for the user. Therefore, we
    // should not return any errors here since it would overwrite the actionable
    // error message from EnableMotion().
    return OkStatus();
  }

  auto cleanup_in_error_case =
      absl::MakeCleanup([&] { motion_enabled_ = false; });
  ProcessForceTorqueCommand();
  intrinsic::InvalidUntilSet<
      intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>*
      alarm_ptr;
  current_alarm_state_buffer_.GetActiveBuffer(&alarm_ptr);
  intrinsic::InvalidUntilSet<
      intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>
      alarm = *alarm_ptr;
  if (motion_enabled_) {
    // Clear the OPCUA buffer so that we don't use older OPCUA data than is
    // already in the shared memory in case we fault in this or next cycle.
    adio_manager_->ClearOpcuaBuffer();
  }
  // Only use status packet if it is not too old. If it is old, we can use the
  // data provided via OPC-UA.
  if (telemetry_data_queue_.reader()->Empty() ||
      Now() - absl::FromUnixNanos(udp_packet_received_ns_.load()) >
          cycle_duration_ * 25) {
    // Stream Motion packets are missing (> 25 cycles): reset the F/T filter
    // and mark F/T inactive regardless of motion state until packet 204
    // streaming resumes.
    ft_processor_.ResetFilter();
    ft_status_->mutate_enabled(false);
    embedded_force_torque_active_.store(false, std::memory_order_relaxed);
    if (!motion_enabled_) {
      // If ClearFaults() or Prepare() requested a reconfigure while packets
      // are paused, clear any prior GenericError and reset the retry budget
      // now so ICON does not immediately re-fault before packets resume.
      if (ft_reconfigure_requested_.exchange(false,
                                             std::memory_order_acq_rel)) {
        ft_reconfigure_cooldown_cycles_ = 0;
        ft_reconfigure_attempts_ = 0;
        ft_processor_.CancelTare();
        ft_status_->mutate_retare_completed(true);
        ft_status_->mutate_status_code(
            intrinsic_fbs::ForceSensorStatusCode::Ok);
        ft_status_->mutate_raw_status_code(0);
        ft_status_.UpdatedAt(intrinsic::Clock::now());
      }
      // We are using the active set point if stream motion information is not
      // available since we only get this via OPC-UA. And the error should be
      // minor (usually 1e-5 rad difference in bad cases).
      intrinsic::InvalidUntilSet<JointPositionArray>*
          active_joint_position_command;
      active_position_command_buffer_.GetActiveBuffer(
          &active_joint_position_command);
      if (active_joint_position_command->has_value()) {
        if (active_joint_position_command->value().size() < kDof) {
          return intrinsic::icon::InternalError(RealtimeStatus::StrCat(
              "Joint position command size  is ",
              active_joint_position_command->value().size(),
              ", but must be >= ", kDof));
        }
        for (int i = 0; i < kDof; ++i) {
          joint_position_state_->mutable_position()->Mutate(
              i, (**active_joint_position_command)[i]);
        }
      }
      INTRINSIC_RT_RETURN_IF_ERROR(adio_manager_->ReadInputsFromOpcuaBuffer());
    } else if (!alarm.has_value()) {
      alarm =
          intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>(
              "No status packet available.");
    }
    // Reset the previous status packet if there is no packet available.
    previous_status_packet_ = std::nullopt;
    robot_ready_to_receive_commands_ = false;
  } else {
    stream_motion::GeneralizedStatus* status_packet =
        telemetry_data_queue_.reader()->Front();
    if (status_packet == nullptr) {
      return intrinsic::icon::InternalError(
          "Status packet is null. This should never happen.");
    }
    telemetry_data_queue_.reader()->DropFront();
    robot_ready_to_receive_commands_ =
        status_packet->status.IsWaitingForCommandPacket();
    INTRINSIC_RT_RETURN_IF_ERROR(
        InspectPacket(*status_packet, previous_status_packet_, motion_enabled_,
                      cycle_duration_));

    for (int i = 0; i < kDof; ++i) {
      joint_position_state_->mutable_position()->Mutate(
          i, status_packet->joint_angles.at(i));
    }
    UpdateForceTorqueStatus(*status_packet);
    // IO updates via Stream Motion are only available if the robot is enabled,
    // since we need to request which IO block we want to read. The request is
    // only send when we are actively commanding the robot.
    if (!motion_enabled_) {
      // When motion is disabled, we can read the inputs from the buffer, which
      // is filled periodically via OPC-UA.
      INTRINSIC_RT_RETURN_IF_ERROR(adio_manager_->ReadInputsFromOpcuaBuffer());
    }

    previous_status_packet_ = *status_packet;
  }
  if (alarm.has_value()) {
    return intrinsic::icon::UnknownError(alarm.value());
  }
  RealtimeStatus* com_fault;
  const bool new_fault = communication_fault_.GetActiveBuffer(&com_fault);
  if (new_fault && com_fault != nullptr && !com_fault->ok()) {
    return *com_fault;
  }
  std::move(cleanup_in_error_case).Cancel();
  return OkStatus();
}

RealtimeStatus FanucHardwareModule::TickClock(absl::Time cycle_end) {
  if (!realtime_clock_) {
    return intrinsic::icon::InternalError(
        "Realtime clock is not set. Make sure you "
        "have configured the hardware module to be clock driving.");
  }
  if (auto status = realtime_clock_->TickBlockingWithTimeout(
          intrinsic::Clock::now(),  // This clocks need to be always the
                                    // monotonic clock.
          cycle_end - Now());
      !status.ok()) {
    INTRINSIC_RT_LOG_THROTTLED(WARNING)
        << "Failed to tick clock: " << status.ToString();
    INTRINSIC_RT_RETURN_IF_ERROR(realtime_clock_->Reset(cycle_duration_));
  }
  return OkStatus();
}

absl::Status FanucHardwareModule::VerifyAndSetupConfiguration() {
  INTR_RET_CHECK_NE(verification_and_setup_service_, nullptr);
  ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Mode mode =
      intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
          VERIFY_AND_FAULT;
  if (fanuc_config_.has_automated_setup()) {
    mode = fanuc_config_.automated_setup().mode();
  }
  std::vector<
      ::intrinsic_proto::icon::FanucConfig_VerificationAndSetupConfig_Feature>
      disabled_features = {};
  absl::c_transform(
      fanuc_config_.automated_setup().disabled_features(),
      std::back_inserter(disabled_features), [](const auto& feature) {
        return static_cast<::intrinsic_proto::icon::
                               FanucConfig_VerificationAndSetupConfig_Feature>(
            feature);
      });
  return verification_and_setup_service_->VerifyAndSetup(mode,
                                                         disabled_features);
}

absl::Status FanucHardwareModule::ProvideInspectionData(
    intrinsic_proto::icon::v1::HardwareModuleInspectionData& data) {
  if (opcua_client_ == nullptr) {
    return absl::FailedPreconditionError("OPC-UA client is not initialized.");
  }
  intrinsic_proto::icon::FanucInspectionData fanuc_inspection;
  // First, add the data that is independent of the OPCUA connection and readily
  // available.
  fanuc_inspection.set_stream_motion_active(communication_active_);
  const auto clocks_diff =
      UsingMonotonicClock() ? absl::Now() - ToAbslTime(intrinsic::Clock::now())
                            : absl::ZeroDuration();
  INTR_RETURN_IF_ERROR(intrinsic::FromAbslTime(
      clocks_diff + absl::FromUnixNanos(udp_packet_received_ns_),
      fanuc_inspection.mutable_last_stream_motion_packet_received()));
  fanuc_inspection.set_robot_ready_to_receive_commands(
      robot_ready_to_receive_commands_);
  fanuc_inspection.set_embedded_force_torque_active(
      embedded_force_torque_active_.load(std::memory_order_relaxed));
  fanuc_inspection.set_force_sensor_type(
      force_sensor_type_.load(std::memory_order_relaxed));

  {
    absl::MutexLock lock(&inspection_data_mutex_);
    for (const auto& alarm : inspection_data_.alarms) {
      if (!alarm.description.empty()) {
        data.mutable_active_alarms()->add_events()->set_message(
            alarm.description);
      }
    }
    for (const auto& event : inspection_data_.event_history) {
      *data.mutable_event_history()->add_events() = event;
    }

    auto* const safety_status = data.mutable_safety_status();
    safety_status->set_estop_button_status(
        inspection_data_.is_estop_active
            ? intrinsic_proto::icon::BUTTON_STATUS_ENGAGED
            : intrinsic_proto::icon::BUTTON_STATUS_DISENGAGED);

    safety_status->set_mode_of_safe_operation(inspection_data_.operation_mode);

    // Now add some hardware specific data.
    *fanuc_inspection.mutable_payload() =
        intrinsic::ToProto(inspection_data_.payload);

    fanuc_inspection.set_max_payload(inspection_data_.max_payload_kg);

    if (inspection_data_.uptime != absl::ZeroDuration()) {
      absl::Duration current_uptime = inspection_data_.uptime;
      // Extrapolate the uptime based on the last time it was updated from
      // the robot controller to provide a continuous uptime even when
      // motion is enabled and we're not polling the robot controller.
      if (inspection_data_.last_uptime_update_time != absl::InfinitePast()) {
        current_uptime += Now() - inspection_data_.last_uptime_update_time;
      }
      INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
          current_uptime, fanuc_inspection.mutable_fanuc_control_box_uptime()));
    }
    fanuc_inspection.set_opcua_connected(inspection_data_.is_connected);
  }

  if (!data.mutable_hardware_specific_data()->PackFrom(fanuc_inspection)) {
    return absl::InternalError("Failed to pack fanuc_inspection");
  }

  auto& cycle_metrics = *fanuc_inspection.mutable_cycle_metrics();

  {
    // Make copy of ptr since it could be deleted in another thread.
    const auto control_loop_synchronizer = control_loop_synchronizer_;
    if (control_loop_synchronizer) {
      INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
          control_loop_synchronizer_->ClockDifferencePerCycle(),
          cycle_metrics.mutable_clock_difference_per_cycle()));
      INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
          control_loop_synchronizer_->CurrentPhaseShift(),
          cycle_metrics.mutable_current_phase_shift()));
      INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
          control_loop_synchronizer_->CycleCorrection(),
          cycle_metrics.mutable_total_clock_compensation()));
      auto jitter_metrics_to_proto = [](const DurationMetrics& metrics,
                                        auto& proto_metrics) -> absl::Status {
        const std::optional<absl::Duration> avg = metrics.GetAverage();
        const std::optional<absl::Duration> min = metrics.GetMin();
        const std::optional<absl::Duration> max = metrics.GetMax();
        const std::optional<absl::Duration> std_dev = metrics.GetStdDeviation();
        if (avg.has_value()) {
          INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
              *avg, proto_metrics.mutable_average()));
        }
        if (min.has_value()) {
          INTR_RETURN_IF_ERROR(
              intrinsic::FromAbslDuration(*min, proto_metrics.mutable_min()));
        }
        if (max.has_value()) {
          INTR_RETURN_IF_ERROR(
              intrinsic::FromAbslDuration(*max, proto_metrics.mutable_max()));
        }
        if (std_dev.has_value()) {
          INTR_RETURN_IF_ERROR(intrinsic::FromAbslDuration(
              *std_dev, proto_metrics.mutable_standard_deviation()));
        }
        return absl::OkStatus();
      };
      INTR_RETURN_IF_ERROR(jitter_metrics_to_proto(
          control_loop_synchronizer_->CommunicationCycleJitter(),
          *cycle_metrics.mutable_fanuc_cycle_jitter()));
      INTR_RETURN_IF_ERROR(jitter_metrics_to_proto(
          control_loop_synchronizer_->ClockControlCycleJitter(),
          *cycle_metrics.mutable_rt_control_cycle_jitter()));
    }
  }

  if (!data.mutable_hardware_specific_data()->PackFrom(fanuc_inspection)) {
    return absl::InternalError("Failed to pack fanuc_inspection");
  }
  return absl::OkStatus();
}

void FanucHardwareModule::NonRealtimeMonitoringThreadLoop(
    intrinsic::StopToken stop_token) {
  bool previous_motion_enabled = motion_enabled_;
  intrinsic::InvalidUntilSet<
      intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>
      last_alarm_state;
  if (opcua_client_ == nullptr) {
    LOG(ERROR) << "OPC-UA client is not initialized.";
    return;
  }
  while (!stop_token.stop_requested()) {
    const auto start = Now();
    intrinsic::InvalidUntilSet<
        intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>
        current_alarm_state;
    const bool motion_enabled = motion_enabled_;
    std::vector<FanucOpcuaClient::Alarm> active_alarms;
    // Only update the data via opcua if motion is not enabled. If motion is
    // enabled, we use the latest data from before to avoid putting additional
    // load on the network connection that is shared with the realtime
    // communication.
    if (!motion_enabled) {
      UpdateInspectionData(previous_motion_enabled, current_alarm_state,
                           active_alarms);

      // Only read the commanded joint positions if motion is not enabled to not
      // put any additional load on the network connection that is shared with
      // the realtime communication.
      if (const auto status = UpdateCommandJointPositions(); !status.ok()) {
        LOG_EVERY_N_SEC(ERROR, 10)
            << "Failed to update command joint positions: " << status;
      }
      if (adio_manager_ != nullptr) {
        if (const auto status =
                adio_manager_->UpdateInputsNonRealtime(*opcua_client_);
            !status.ok()) {
          LOG_EVERY_N_SEC(ERROR, 10)
              << "Failed to update inputs (non realtime): " << status;
        }
      } else {
        LOG_FIRST_N(WARNING, 1) << "No adio manager is set.";
      }
    }

    if (auto status =
            current_alarm_state_buffer_.UpdateBuffer(current_alarm_state);
        !status.ok()) {
      LOG_EVERY_N_SEC(ERROR, 10)
          << "Failed to update alarm state buffer: " << status;
    }

    // Only log once after the alarm state changed to not ok.
    if (current_alarm_state.has_value() && !last_alarm_state.has_value() &&
        position_command_buffer_ != nullptr) {
      if (absl::Status status = position_command_buffer_->LogCompleteBuffer();
          !status.ok()) {
        LOG(ERROR) << "Failed to log position command buffer: " << status;
      }
    }
    if (current_alarm_state.has_value() &&
        (!last_alarm_state.has_value() ||
         *current_alarm_state != *last_alarm_state)) {
      absl::MutexLock lock(&inspection_data_mutex_);
      for (auto it = active_alarms.rbegin(); it != active_alarms.rend(); ++it) {
        const auto& alarm = *it;
        intrinsic_proto::icon::v1::Event event;

        event.set_message(alarm.description);
        if (auto status =
                intrinsic::FromAbslTime(absl::Now(), event.mutable_timestamp());
            !status.ok()) {
          LOG_EVERY_N_SEC(ERROR, 10) << "Failed to set timestamp: " << status;
        }
        event.set_severity(intrinsic_proto::icon::v1::Event::ERROR);
        // Do not log the same event twice.
        if (!inspection_data_.event_history.empty() &&
            inspection_data_.event_history.front().message() ==
                alarm.description) {
          continue;
        }
        inspection_data_.event_history.push_front(event);

        // Keep the event history to a defined size.
        while (inspection_data_.event_history.size() > kEventHistoryMaxSize) {
          inspection_data_.event_history.pop_back();
        }
      }
    }
    last_alarm_state = current_alarm_state;
    previous_motion_enabled = motion_enabled;
    const auto cycle_duration = Now() - start;
    absl::SleepFor(kOpcuaTargetCycleDuration - cycle_duration);
  }
}

std::shared_ptr<ControlLoopSynchronizer>
FanucHardwareModule::CreateControlLoopSynchronizer() {
  const auto now = [] { return Now(); };
  const auto read_motion_status =
      [this, now](
          RealtimeStatus fault_reason,
          std::optional<absl::Time>& receive_time_opt) -> RealtimeStatus {
    if (!fault_reason.ok()) {
      *communication_fault_.GetFreeBuffer() = fault_reason;
      communication_fault_.CommitFreeBuffer();
    }
    // We only check for stale data once motion is enabled.
    bool check_for_stale_data = false;
    if (motion_enabled_) {
      check_for_stale_data = cycles_until_checking_for_stale_data_.value_or(
                                 kCyclesUntilCheckingForStaleData) <= 0;
      *cycles_until_checking_for_stale_data_ =
          std::max<ssize_t>(0, *cycles_until_checking_for_stale_data_ - 1);
    }
    const auto status_packet{motion_client_->ReadStatus(
        motion_enabled_, check_for_stale_data, receive_time_opt)};
    if (status_packet.ok()) {
      INTRINSIC_RT_LOG_FIRST(INFO) << "Received first status packet";
      // Convert from realtime to monotonic
      if (receive_time_opt.has_value()) {
        INTRINSIC_RT_ASSIGN_OR_RETURN(receive_time_opt,
                                      RealtimeToMonotonic(*receive_time_opt));
      }
      udp_packet_received_ns_ =
          absl::ToUnixNanos(receive_time_opt.value_or(now()));
      if (!telemetry_data_queue_.writer()->Insert(*status_packet)) {
        // This likely indicates a UDP queue buildup from which we cannot easily
        // recover. Since we expect this to be a rare edge case, we
        // intentionally trigger a fatal error to force a clean restart.
        return intrinsic::icon::AbortedError(RealtimeStatus::StrCat(
            "Failed to insert status packet into queue. Current size: ",
            telemetry_data_queue_.Size()));
      }
      return OkStatus();
    } else if (status_packet.status().code() ==
               absl::StatusCode::kDeadlineExceeded) {
      // Note: `motion_client_->ReadStatus()` returns a kDeadlineExceeded status
      // if the timeout is reached. That means no package is available on the
      // UDP socket.
      return intrinsic::icon::DeadlineExceededError(RealtimeStatus::StrCat(
          "No StreamMotion packet available until timeout of ",
          absl::ToDoubleMilliseconds(motion_client_->GetTimeout()),
          " ms: ", status_packet.status().ToString()));

    } else {
      return status_packet.status();
    }
  };
  const auto tick_clock = [this](absl::Time cycle_end) -> RealtimeStatus {
    if (activated_) {
      return TickClock(cycle_end);
    }
    return OkStatus();
  };
  const auto sleep_for = [](absl::Duration d) {
    const auto deadline = ToAbslTime(intrinsic::Clock::now()) + d;
    struct timespec deadline_ts = absl::ToTimespec(deadline);
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline_ts, NULL);
  };
  return std::make_shared<ControlLoopSynchronizer>(
      read_motion_status, tick_clock, now, sleep_for,
      stream_motion_communication_thread_options_, cycle_duration_,
      desired_phase_shift_);
}

absl::StatusOr<
    std::pair<SystemVariableMappings, std::vector<ConfigurationValue>>>
FanucHardwareModule::GetControlBoxConfigAndMappings(
    const FanucVersion& control_box_version, FanucIndex payload_index,
    absl::string_view user_input_signals_var_name, int16_t filter_length) {
  SystemVariableMappings system_variable_mappings;
  std::vector<ConfigurationValue> config_values;
  switch (control_box_version.type) {
    case FanucControlBoxVersion::kR30iBPlus: {
      config_values = fanuc::FanucR30iBPlusConfigurationValues(
          fanuc_config_.automated_setup().robot_model(), filter_length);
      INTR_ASSIGN_OR_RETURN(system_variable_mappings,
                            SystemVariableMappings::CreateForR30iBPlus(
                                /*address_start=*/FanucIndex(1), payload_index,
                                user_input_signals_var_name));
      break;
    }
    case FanucControlBoxVersion::kR50iA: {
      config_values = fanuc::FanucR50iAConfigurationValues(
          fanuc_config_.automated_setup().robot_model(), filter_length);
      INTR_ASSIGN_OR_RETURN(system_variable_mappings,
                            SystemVariableMappings::CreateForR50iA(
                                /*address_start=*/FanucIndex(1), payload_index,
                                user_input_signals_var_name));
      break;
    }
    case FanucControlBoxVersion::kUnknown:
    default:
      return absl::InternalError(
          absl::StrCat("Unknown FANUC control box version - raw string: ",
                       control_box_version.raw_version));
  }
  return std::make_pair(std::move(system_variable_mappings),
                        std::move(config_values));
}

// Do not call while real time loop is running.
RealtimeStatusOr<std::optional<stream_motion::GeneralizedStatus>>
FanucHardwareModule::EmptyUdpQueue() {
  const auto previous_timeout = motion_client_->GetTimeout();
  motion_client_->SetTimeout(absl::ZeroDuration());
  size_t packets_found = 0;
  std::optional<absl::Time> receive_time;
  auto cleanup = absl::Cleanup([this, &previous_timeout] {
    motion_client_->SetTimeout(previous_timeout);
  });
  stream_motion::GeneralizedStatus last_status_packet;
  while (true) {
    const auto status_packet{
        motion_client_->ReadStatus(/*read_ios=*/false, false, receive_time)};
    if (!status_packet.ok()) {
      break;
    }
    last_status_packet = *status_packet;
    ++packets_found;
    // Sanity check to avoid infinite loop. Should never happen.
    if (packets_found > 1000) {
      return intrinsic::icon::InternalError(
          "Read more than 1k packets from UDP socket. Is reading slower than "
          "the FANUC control loop?");
    }
  }

  INTRINSIC_RT_LOG(INFO)
      << "Read " << packets_found
      << " packets from UDP queue. Using latest if available.";
  if (packets_found > 0) {
    return std::optional<stream_motion::GeneralizedStatus>(last_status_packet);
  }
  return std::optional<stream_motion::GeneralizedStatus>();
}

}  // namespace fanuc

// Register the interfaces we use.
namespace intrinsic::icon {
namespace hardware_interface_traits {
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointPositionCommand,
                                 intrinsic_fbs::BuildJointPositionCommand,
                                 "intrinsic_fbs.JointPositionCommand")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointCommandedPosition,
                                 intrinsic_fbs::BuildJointCommandedPosition,
                                 "intrinsic_fbs.JointCommandedPosition")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointPositionState,
                                 intrinsic_fbs::BuildJointPositionState,
                                 "intrinsic_fbs.JointPositionState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointVelocityState,
                                 intrinsic_fbs::BuildJointVelocityState,
                                 "intrinsic_fbs.JointVelocityState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointLimits,
                                 intrinsic_fbs::BuildJointLimits,
                                 "intrinsic_fbs.JointLimits")

INTRINSIC_ADD_HARDWARE_INTERFACE(::intrinsic_fbs::PayloadCommand,
                                 intrinsic_fbs::BuildPayloadCommand,
                                 "intrinsic_fbs.PayloadCommand")

INTRINSIC_ADD_HARDWARE_INTERFACE(::intrinsic_fbs::PayloadState,
                                 intrinsic_fbs::BuildPayloadState,
                                 "intrinsic_fbs.PayloadState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::ForceTorqueCommand,
                                 intrinsic_fbs::CreateFbsForceTorqueCommand,
                                 "intrinsic_fbs.ForceTorqueCommand")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::ForceTorqueStatus,
                                 intrinsic_fbs::CreateFbsForceTorqueStatus,
                                 "intrinsic_fbs.ForceTorqueStatus")

}  // namespace hardware_interface_traits
}  // namespace intrinsic::icon

REGISTER_HARDWARE_MODULE(fanuc::FanucHardwareModule)
