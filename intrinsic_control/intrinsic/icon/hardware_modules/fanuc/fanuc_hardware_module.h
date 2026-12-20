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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_HARDWARE_MODULE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_HARDWARE_MODULE_H_

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <utility>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/control/algorithms/joint_limit_checker.h"
#include "intrinsic/icon/control/realtime_clock_interface.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/hardware_module_interface.h"
#include "intrinsic/icon/hal/hardware_module_util.h"
#include "intrinsic/icon/hal/interfaces/force_torque.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_limits.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/payload_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/payload_state.fbs.h"
#include "intrinsic/icon/hal/proto/hardware_module_inspection.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/adio_manager_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/control_loop_synchronizer.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_service.h"
#include "intrinsic/icon/hardware_modules/fanuc/limit_provider_service.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/hardware_modules/joint_position_log_buffer.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"
#include "intrinsic/icon/interprocess/binary_futex_condition_variable.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/fixed_string.h"
#include "intrinsic/icon/utils/multiple_producer_single_consumer_async_buffer.h"
#include "intrinsic/icon/utils/realtime_metrics.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/math/signals/butter_filter2.h"
#include "intrinsic/platform/common/buffers/realtime_write_queue.h"
#include "intrinsic/platform/common/buffers/rt_queue.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"

namespace fanuc {

// Default frequency of the hardware module.
static constexpr int kDefaultFrequency = 250;

// Hardware module for FANUC robots supporting StreamMotion.
class FanucHardwareModule final
    : public intrinsic::icon::HardwareModuleInterface {
 public:
  using JointPositionArray = std::array<float, stream_motion::kMaxAxisNumber>;

  // Configuration options that are only needed for testing.
  struct Configuration {
    uint16_t ftp_port;
    uint16_t opcua_port;
    uint16_t stream_motion_port;
    bool wait_for_phase_alignment;
  };
  explicit FanucHardwareModule(Configuration configuration =
                                   {
                                       .ftp_port = 21,
                                       .opcua_port = 4880,
                                       .stream_motion_port = 60015,
                                       .wait_for_phase_alignment = true,
                                   })
      : configuration_(configuration) {};

  // Initializes a UDP connection to FANUC's stream motion server.
  // Fails if no connection can be established.
  absl::Status Init(
      intrinsic::icon::HardwareModuleInitContext& init_context) override;

  // Prepares the hardware module for realtime operation.
  absl::Status Prepare() override;

  // Activates the hardware module.
  intrinsic::icon::RealtimeStatus Activate() override;

  // Activates the hardware module.
  intrinsic::icon::RealtimeStatus Deactivate() override;

  // Enables motion commands for the hardware module.
  absl::Status EnableMotion() override;

  // Signals that the hardware module is now enabled.
  intrinsic::icon::RealtimeStatus Enabled() override;

  // Signals that the hardware module is now disabled.
  intrinsic::icon::RealtimeStatus Disabled() override;

  // Disables motion commands for the hardware module.
  absl::Status DisableMotion() override;

  // Clears existing faults on the hardware module.
  absl::Status ClearFaults() override;

  // Shuts down the hardware module.
  absl::Status Shutdown() override;

  // Reads current robot joint values.
  // Updates joint position states read from the FANUC controller over
  // its UDP client.
  intrinsic::icon::RealtimeStatus ReadStatus() override;

  // Applies joint position commands and sends them to the FANUC controller over
  // its UDP client.
  intrinsic::icon::RealtimeStatus ApplyCommand() override;

  // Reads some inspection data from OPCUA server such as active alarms and
  // writes them to the event history.
  absl::Status ProvideInspectionData(
      intrinsic_proto::icon::v1::HardwareModuleInspectionData& data) override;

  // Checks the packet for validity based on the given state.
  static intrinsic::icon::RealtimeStatus InspectPacket(
      const stream_motion::GeneralizedStatus& packet,
      const intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus>&
          previous_packet,
      bool motion_enabled, absl::Duration cycle_duration);

  // Real-time safe state machine for software taring and optional 2nd-order
  // Butterworth low-pass filtering on the FANUC embedded force/torque
  // interface.
  struct ForceTorqueProcessor {
    // Upper bound on cutoff_hz / sample_rate_hz to stay below Nyquist.
    static constexpr double kMaxLowpassCutoffRatio = 0.45;

    // Configures a 2nd-order Butterworth low-pass filter for `cutoff_hz` at
    // `sample_rate_hz`. Non-positive, non-finite, or >= 0.45 * sample_rate_hz
    // cutoffs disable filtering (passthrough).
    void ConfigureLowpass(double cutoff_hz, double sample_rate_hz) {
      filter_initialized = false;
      if (!std::isfinite(cutoff_hz) || !std::isfinite(sample_rate_hz) ||
          cutoff_hz <= 0.0 || sample_rate_hz <= 0.0 ||
          cutoff_hz >= kMaxLowpassCutoffRatio * sample_rate_hz) {
        lpf_enabled = false;
        return;
      }
      lpf_enabled = lpf.Init(intrinsic::eigenmath::Vector6d::Zero(),
                             sample_rate_hz, cutoff_hz);
    }

    // Resets filter delay lines so the next valid reading starts bump-free.
    void ResetFilter() INTRINSIC_CHECK_REALTIME_SAFE {
      filter_initialized = false;
    }

    // Aborts any in-progress tare window while preserving the last completed
    // tare offset.
    void CancelTare() INTRINSIC_CHECK_REALTIME_SAFE {
      taring_in_progress = false;
      remaining_taring_cycles = 0;
      tare_count = 0;
      tare_accum.setZero();
    }

    // Resets filter delay lines and tare state while preserving configured
    // low-pass filter coefficients.
    void Reset() INTRINSIC_CHECK_REALTIME_SAFE {
      ResetFilter();
      CancelTare();
      tare_offset.setZero();
    }

    // Starts a multi-cycle tare averaging window over unfiltered raw readings.
    void StartTare(int32_t num_taring_cycles) INTRINSIC_CHECK_REALTIME_SAFE {
      taring_in_progress = true;
      remaining_taring_cycles = std::max<int32_t>(1, num_taring_cycles);
      tare_accum.setZero();
      tare_count = 0;
    }

    // Processes one raw 6-DoF [Fx, Fy, Fz, Tx, Ty, Tz] packet reading
    // (un-negated, because ICON's ForceTorqueSensorFeature negates once) and
    // returns the tared, optionally low-pass-filtered 6-DoF wrench.
    intrinsic::eigenmath::Vector6d ProcessReading(
        const std::array<float, 3>& raw_force,
        const std::array<float, 3>& raw_torque) INTRINSIC_CHECK_REALTIME_SAFE {
      intrinsic::eigenmath::Vector6d raw;
      raw << static_cast<double>(raw_force[0]),
          static_cast<double>(raw_force[1]), static_cast<double>(raw_force[2]),
          static_cast<double>(raw_torque[0]),
          static_cast<double>(raw_torque[1]),
          static_cast<double>(raw_torque[2]);
      if (taring_in_progress) {
        tare_accum += raw;
        ++tare_count;
        --remaining_taring_cycles;
        if (remaining_taring_cycles <= 0) {
          tare_offset = tare_accum / static_cast<double>(tare_count);
          taring_in_progress = false;
          // Snap filter state bump-free to the freshly zeroed reading.
          filter_initialized = false;
        }
      }
      const intrinsic::eigenmath::Vector6d tared = raw - tare_offset;
      if (!lpf_enabled) {
        return tared;
      }
      if (!filter_initialized) {
        lpf.Reset(tared);
        filter_initialized = true;
        return tared;
      }
      lpf.Update(tared);
      return lpf.GetOutput();
    }

    bool taring_in_progress = false;
    int32_t remaining_taring_cycles = 0;
    int32_t tare_count = 0;
    intrinsic::eigenmath::Vector6d tare_accum =
        intrinsic::eigenmath::Vector6d::Zero();
    intrinsic::eigenmath::Vector6d tare_offset =
        intrinsic::eigenmath::Vector6d::Zero();

    bool lpf_enabled = false;
    bool filter_initialized = false;
    intrinsic::ButterFilter2<intrinsic::eigenmath::Vector6d> lpf;
  };

  static constexpr int kFtReconfigureCooldownCycles = 250;
  static constexpr int kMaxIdleFtReconfigureAttempts = 5;

  void SetControlLoopSynchronizerTestOnly(
      std::shared_ptr<ControlLoopSynchronizer> control_loop_synchronizer) {
    control_loop_synchronizer_ = control_loop_synchronizer;
  }

  void SetMotionClientTestOnly(
      std::unique_ptr<stream_motion::StreamMotionClientInterface>
          motion_client) {
    motion_client_ = std::move(motion_client);
  }

  void SetMotionEnabledTestOnly(bool enabled) { motion_enabled_ = enabled; }

  bool ForceTorqueReconfigureRequestedTestOnly() const {
    return ft_reconfigure_requested_.load(std::memory_order_acquire);
  }

  intrinsic::icon::RealtimeStatus ReadMotionStatusTestOnly() {
    std::optional<absl::Time> receive_time;
    return control_loop_synchronizer_->ReadMotionStatus(
        intrinsic::icon::OkStatus(), receive_time);
  }

  void ProcessForceTorqueCommandTestOnly() INTRINSIC_CHECK_REALTIME_SAFE {
    ProcessForceTorqueCommand();
  }

  void UpdateForceTorqueStatusTestOnly(
      const stream_motion::GeneralizedStatus& status_packet)
      INTRINSIC_CHECK_REALTIME_SAFE {
    UpdateForceTorqueStatus(status_packet);
  }

 private:
  // Sets the payload on the FANUC controller if it was commanded. Afterwards,
  // starts the program on the robot controller.
  absl::Status MaybeSetPayloadAndStartProgram();
  // Verifies and optionally sets up the configuration of the FANUC controller,
  // depending on the verification and setup mode.
  absl::Status VerifyAndSetupConfiguration();
  // Reads alarm state and other data from OPCUA. Provides the active fault to
  // the realtime thread if available and motion is not enabled. Also reads the
  // joint position state from OPCUA and provides them to the realtime thread.
  void NonRealtimeMonitoringThreadLoop(intrinsic::StopToken stop_token);

  // Ticks the ICON realtime clock. If ticking fails, resets the clock. Returns
  // an error if the clock cannot be reset or if the clock is not set.
  intrinsic::icon::RealtimeStatus TickClock(absl::Time cycle_end)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Fetches the control box version and creates the corresponding system
  // variable mappings and configuration values.
  absl::StatusOr<
      std::pair<SystemVariableMappings, std::vector<ConfigurationValue>>>
  GetControlBoxConfigAndMappings(const FanucVersion& control_box_version,
                                 FanucIndex payload_index,
                                 absl::string_view user_input_signals_var_name,
                                 int16_t filter_length);

  // Reads all packets currently in the UDP queue and returns the latest one, if
  // any.
  intrinsic::icon::RealtimeStatusOr<
      std::optional<stream_motion::GeneralizedStatus>>
  EmptyUdpQueue();
  // Waits for the FANUC and ICON loop to align to a desired phase shift,
  // controlled by `control_loop_synchronizer_`.
  absl::Status WaitForPhaseShiftAlignment(absl::Duration timeout) const;

  // Creates and initializes a `ControlLoopSynchronizer` for managing
  // communication and clock synchronization.
  std::shared_ptr<ControlLoopSynchronizer> CreateControlLoopSynchronizer();

  // Sends the final packet to the FANUC controller with the end-of-stream flag
  // set to gracefully stop communication.
  intrinsic::icon::RealtimeStatus SendLastPacket();

  // Update the commanded joint positions either over OPC UA or Stream Motion in
  // case the Stream Motion implementation supports it. Otherwise we fall back
  // to OPC UA.
  absl::Status UpdateCommandJointPositions() INTRINSIC_NON_REALTIME_ONLY;

  // Updates the inspection data by fetching information from the FANUC
  // controller via OPC-UA.
  void UpdateInspectionData(
      bool previous_motion_enabled,
      intrinsic::InvalidUntilSet<
          intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>&
          current_alarm_state,
      std::vector<FanucOpcuaClient::Alarm>& active_alarms);

  // Resets F/T processor, retry counters, inspection flags, and status handle
  // while preserving the configured low-pass filter coefficients.
  void ResetForceTorqueState();

  // Handles incoming ForceTorqueCommand tare requests from ICON.
  void ProcessForceTorqueCommand() INTRINSIC_CHECK_REALTIME_SAFE;

  // Populates the ForceTorqueStatus HAL interface from a Stream Motion status
  // packet when the embedded 6-DoF force/torque sensor (kEmbedded) is active.
  void UpdateForceTorqueStatus(const stream_motion::GeneralizedStatus&
                                   status_packet) INTRINSIC_CHECK_REALTIME_SAFE;

  // Configuration options hidden from the user since they are only needed for
  // testing.
  Configuration configuration_;

  // Configuration of the FANUC hardware module by the user.
  intrinsic_proto::icon::FanucConfig fanuc_config_;
  // UDP Packet wrapper for FANUC's stream motion.
  std::unique_ptr<stream_motion::StreamMotionClientInterface> motion_client_;
  std::unique_ptr<stream_motion::GeneralizedCommand> command_packet_;

  std::unique_ptr<FanucOpcuaClient> opcua_client_;
  // The version of the connected FANUC control box.
  intrinsic::InvalidUntilSet<FanucVersion> control_box_version_;

  // HAL interface handles.
  intrinsic::icon::StrictHardwareInterfaceHandle<
      intrinsic_fbs::JointPositionCommand>
      joint_position_command_;
  // State of the commanded position as received via OPC-UA from the FANUC
  // controller. This helps avoiding jerk limit violations, which occur on some
  // robot models since there is no jump between initial command and active
  // command after enabling. After enabling, the last by ICON commanded position
  // is reported.
  ::intrinsic::icon::MutableHardwareInterfaceHandle<
      ::intrinsic_fbs::JointCommandedPosition>
      joint_commanded_position_;
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::JointPositionState>
      joint_position_state_;
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::JointVelocityState>
      joint_velocity_state_;

  intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::JointLimits>
      system_joint_limits_;
  intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::PayloadCommand>
      payload_command_;
  intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::PayloadState>
      payload_state_;
  intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::ForceTorqueCommand>
      ft_command_;
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::ForceTorqueStatus>
      ft_status_;

  int64_t last_ft_command_updates_ = 0;
  ForceTorqueProcessor ft_processor_;
  // True if `FanucConfig.embedded_force_torque` is set, i.e. the hardware
  // module may select the embedded force sensor with packet 205.
  bool embedded_force_torque_enabled_ = false;
  std::optional<uint32_t> last_logged_force_sensor_type_;
  int ft_reconfigure_cooldown_cycles_ = 0;
  int ft_reconfigure_attempts_ = 0;
  // Set by Prepare()/ClearFaults() after StartCommunication() so ReadStatus()
  // sends packet 205 immediately on the first confirmed packet 204 without
  // blocking sleeps.
  std::atomic<bool> ft_reconfigure_requested_ = false;
  static_assert(decltype(ft_reconfigure_requested_)::is_always_lock_free);

  // Clock that drives the ICON. Will be ticked from the reader thread
  // if `Activate()` was called.
  intrinsic::icon::RealtimeClockInterface* realtime_clock_;
  std::atomic<bool> communication_active_ = false;
  std::atomic<bool> motion_enabled_ = false;
  // True in the phase after Activate() and before Deactivate() is called.
  std::atomic<bool> activated_ = false;
  // Queue that is filled by the stream motion communication thread and read by
  // ReadStatus().
  intrinsic::RealtimeQueue<stream_motion::GeneralizedStatus>
      telemetry_data_queue_ =
          intrinsic::RealtimeQueue<stream_motion::GeneralizedStatus>{10};
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus>
      previous_status_packet_;
  // Contains the `robot_ready_to_receive_commands` state from the stream motion
  // server. Updated in ReadStatus().
  std::atomic_bool robot_ready_to_receive_commands_ = false;
  // Duration of a single control cycle.
  absl::Duration cycle_duration_ = absl::Seconds(1.0 / kDefaultFrequency);
  // Time of the last stream motion UDP packet received from the robot.
  std::atomic<int64_t> udp_packet_received_ns_ = 0;
  static_assert(decltype(udp_packet_received_ns_)::is_always_lock_free);
  // Latest embedded F/T activation state and packet 204 sensor type, mirrored
  // lock-free from ReadStatus() for ProvideInspectionData().
  std::atomic<bool> embedded_force_torque_active_ = false;
  static_assert(decltype(embedded_force_torque_active_)::is_always_lock_free);
  std::atomic<uint32_t> force_sensor_type_ = 0;
  static_assert(decltype(force_sensor_type_)::is_always_lock_free);

  // The limits reported by the FANUC controller. Unit is degree!
  stream_motion::Limits fanuc_limits_;
  // The maximum system limits computed with `fanuc_limits_deg_`. Unit is
  // radian.
  intrinsic::JointLimits system_limits_;
  // The maximum application limits computed with `expected_system_limits_`.
  // Unit is radian.
  intrinsic::JointLimits application_limits_;

  // The system limits which are currently used in ICON. Unit is radian. These
  // limits have to be within the `system_limits_`.
  intrinsic::JointLimits icon_system_limits_;

  // The mass of the maximum allowed payload.
  intrinsic::InvalidUntilSet<double> max_payload_mass_kg_;

  // Checks the command sent to the controller.
  std::unique_ptr<intrinsic::icon::JointLimitChecker> fanuc_limit_checker_;
  // Checks the command received from ICON.
  std::unique_ptr<intrinsic::icon::JointLimitChecker> icon_limit_checker_;
  // Buffer for the position command received from ICON. Used to log the last x
  // position commands on error.
  std::unique_ptr<intrinsic::icon::JointPositionLogBuffer>
      position_command_buffer_;
  // Buffer for the position command received from the FANUC controller. Used to
  // avoid jerk limit violations after enabling by using the last commanded
  // position from the FANUC controller as the first position command from ICON
  // side.
  intrinsic::MultipleProducerSingleConsumerAsyncBuffer<
      intrinsic::InvalidUntilSet<JointPositionArray>>
      active_position_command_buffer_;

  // Buffer for the current alarm state as received from the FANUC controller
  // via OPC-UA.
  intrinsic::MultipleProducerSingleConsumerAsyncBuffer<
      intrinsic::InvalidUntilSet<
          intrinsic::icon::FixedString<intrinsic_fbs::kMaxFaultReasonLength>>>
      current_alarm_state_buffer_;
  // Faults reported by the communication thread of the ControlLoopSynchronizer
  // to be forwarded by ReadStatus();
  intrinsic::AsyncBuffer<intrinsic::icon::RealtimeStatus> communication_fault_;
  // Manages the digital inputs and outputs of the FANUC controller either by
  // updating them over OPC UA or via Stream Motion.
  AdioManagerInterface* adio_manager_ = nullptr;
  // We only want to verify and setup the configuration once after Prepare() or
  // ClearFaults() since it would slow down the normal enable operation, e.g.
  // when a new payload is set.
  std::atomic<bool> first_enabling_after_prepare_or_clear_faults_ = true;

  std::unique_ptr<intrinsic::icon::LimitProviderService>
      limit_provider_service_;

  absl::Mutex inspection_data_mutex_;
  struct InspectionData {
    std::vector<FanucOpcuaClient::Alarm> alarms;
    std::deque<intrinsic_proto::icon::v1::Event> event_history;
    double max_payload_kg;
    intrinsic::RobotPayload payload;
    absl::Duration uptime;
    absl::Time last_uptime_update_time = absl::InfinitePast();
    bool is_connected = false;
    bool is_estop_active = false;
    intrinsic_proto::icon::ModeOfSafeOperation operation_mode =
        intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_UNKNOWN;
  };
  InspectionData inspection_data_ ABSL_GUARDED_BY(inspection_data_mutex_);

  std::unique_ptr<FanucVerificationAndSetupService>
      verification_and_setup_service_;
  // This state machine makes sure that the robot can't be moved at the same
  // time as the verification and setup is run by the gRPC service.
  intrinsic::icon::RobotControlBoxSetupStateMachine
      robot_control_box_setup_state_machine_;

  // Threads should be destroyed first so that they don't access other class
  // members after they are destroyed.
  intrinsic::Thread alarm_thread_;
  intrinsic::ThreadOptions stream_motion_communication_thread_options_;
  // Contains the cycles until checking for stale data. Set in `Enabled()` and
  // decreased in `ReadStatus()`. Reset in `Disabled()`.
  intrinsic::InvalidUntilSet<ssize_t> cycles_until_checking_for_stale_data_ = 0;

  // Desired phase shift between the FANUC control cycle and the ICON control
  // cycle.
  absl::Duration desired_phase_shift_;
  // Must be last member since it uses references to lots of other members!
  std::shared_ptr<ControlLoopSynchronizer> control_loop_synchronizer_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_HARDWARE_MODULE_H_
