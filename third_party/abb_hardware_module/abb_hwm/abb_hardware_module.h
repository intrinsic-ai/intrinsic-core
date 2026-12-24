#ifndef ABB_HARDWARE_MODULE_ABB_HWM_ABB_HARDWARE_MODULE_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_ABB_HARDWARE_MODULE_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/control/algorithms/joint_position_pid_velocity_controller.h"
#include "intrinsic/icon/control/safety/safety_messages.fbs.h"
#include "intrinsic/icon/control/safety/safety_messages_utils.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_interface_traits.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/hardware_module_interface.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hal/interfaces/io_controller_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state_utils.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/io_timing_log.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_server.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_egm_utils.h"
#include "third_party/abb_hardware_module/utils/rate_monitor.h"

namespace abb_hardware_module {

// Default frequency of the hardware module.
static constexpr int kDefaultFrequency = 250;

class AbbHardwareModule final
    : public intrinsic::icon::HardwareModuleInterface {
 public:
  // Configuration parameters for the ABB Hardware Module. These are resultant
  // from parsing the proto config of the module and adding default values where
  // absent from the proto config.
  struct AbbConfig {
    int num_dofs;
    std::string robot_controller_ip;
    int egm_port;
    int rws_port;
    int egm_sequence_tolerance;
    std::optional<std::string> robot_type;
    ::intrinsic_proto::icon::EgmConfig egm_config;
    std::optional<
        intrinsic_proto::icon::JointPositionPidVelocityControllerConfig>
        advanced_control_config;
    // Set only if digital IO signals are configured.
    std::optional<::intrinsic_proto::icon::DigitalIoConfig> digital_io;
  };

  explicit AbbHardwareModule();

  absl::Status Init(intrinsic::icon::HardwareModuleInitContext& init_context)
      override INTRINSIC_NON_REALTIME_ONLY;

  intrinsic::icon::RealtimeStatus Activate() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus Deactivate() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus Enabled() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus Disabled() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  absl::Status Prepare() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status EnableMotion() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status DisableMotion() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status ClearFaults() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status Shutdown() override INTRINSIC_NON_REALTIME_ONLY;

  intrinsic::icon::RealtimeStatus ReadStatus() override
      INTRINSIC_CHECK_REALTIME_SAFE;

  intrinsic::icon::RealtimeStatus ApplyCommand() override
      INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  absl::Duration cycle_duration_;
  double control_frequency_hz_;

  std::unique_ptr<EgmServer> egm_server_;
  std::unique_ptr<RwsClient> rws_client_;
  RateMonitor rate_monitor_;
  std::unique_ptr<EgmSequenceChecker> egm_sequence_checker_;

  egm_data::EgmRobot egm_robot_;
  egm_data::EgmSensor egm_sensor_;
  std::atomic<bool> ready_for_motion_;
  std::atomic<bool> enabled_;
  std::optional<intrinsic::icon::RealtimeStatus> last_elog_;

  AbbConfig abb_config_;

  std::unique_ptr<intrinsic::icon::JointPositionPIDVelocityController>
      pid_controller_ = nullptr;
  std::optional<intrinsic::eigenmath::VectorNd> last_position_sensed_;

  // Always present; carries RAPID data only while the EGM IO backend is used.
  EgmRapidDataChannel egm_channel_;
  // Digital IO, only set if configured.
  std::unique_ptr<DigitalIoBackend> dio_;
  DigitalIoSignals dio_signals_;
  DigitalOutputCommand dio_cmd_;
  DigitalIoState dio_state_;
  // Only set if digital_io.log_timing is.
  std::unique_ptr<IoTimingLog> io_timing_log_;

  absl::Status ApplyEgmSettings(const ::intrinsic_proto::icon::EgmConfig&
                                    egm_config) INTRINSIC_NON_REALTIME_ONLY;

  absl::Status WaitForDefaultEgmSettings() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WaitForEgmRobotMessage() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WaitForEgmStream() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WaitForStateMachineState(rapid::StateMachineState state)
      INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WaitForReadyForEgmMotion() INTRINSIC_NON_REALTIME_ONLY;

  absl::Status InitInterfaces(
      intrinsic::icon::HardwareInterfaceRegistry& interface_registry)
      INTRINSIC_NON_REALTIME_ONLY;
  absl::Status InitRealtimeClock(const intrinsic::icon::ModuleConfig& config)
      INTRINSIC_NON_REALTIME_ONLY;
  absl::Status ParseConfig(const intrinsic::icon::ModuleConfig& config)
      INTRINSIC_NON_REALTIME_ONLY;
  absl::Status InitInternalState() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status InitAdvancedControl() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status PrepareForMotion() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status InitDigitalIo() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status PrepareDigitalIo() INTRINSIC_NON_REALTIME_ONLY;
  void ReadDigitalOutputCommand() INTRINSIC_CHECK_REALTIME_SAFE;
  void WriteDigitalIoStatus() INTRINSIC_CHECK_REALTIME_SAFE;

  // HAL interface handles.
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::JointPositionState>
      joint_position_state_;
  intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::JointPositionCommand>
      joint_position_command_;
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::JointVelocityState>
      joint_velocity_state_;
  intrinsic::icon::MutableHardwareInterfaceHandle<
      intrinsic_fbs::SafetyStatusMessage>
      safety_status_;
  // Digital IO handles, only valid if digital IO is configured.
  intrinsic::icon::HardwareInterfaceHandle<intrinsic_fbs::DIOCommand>
      digital_outputs_;
  intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::DIOStatus>
      digital_inputs_;
  // Actual levels of the digital outputs on the controller.
  intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::DIOStatus>
      digital_output_state_;
  int iterations_till_update_velocity_;
};

}  // namespace abb_hardware_module

// Register the interfaces we use. In the header, so that code accessing the
// module's interfaces (e.g. tests) sees the same registrations.
namespace intrinsic::icon {
namespace hardware_interface_traits {
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointPositionCommand,
                                 intrinsic_fbs::BuildJointPositionCommand,
                                 "intrinsic_fbs.JointPositionCommand")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointPositionState,
                                 intrinsic_fbs::BuildJointPositionState,
                                 "intrinsic_fbs.JointPositionState")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointVelocityState,
                                 intrinsic_fbs::BuildJointVelocityState,
                                 "intrinsic_fbs.JointVelocityState")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::SafetyStatusMessage,
                                 intrinsic_fbs::BuildSafetyStatusMessage,
                                 "intrinsic_fbs.SafetyStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOStatus,
                                 intrinsic_fbs::BuildDIOStatus,
                                 "intrinsic_fbs.DigitalInputStatus")
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::DIOCommand,
                                 intrinsic_fbs::BuildDIOCommand,
                                 "intrinsic_fbs.DigitalOutputCommand")
}  // namespace hardware_interface_traits
}  // namespace intrinsic::icon

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_ABB_HARDWARE_MODULE_H_
