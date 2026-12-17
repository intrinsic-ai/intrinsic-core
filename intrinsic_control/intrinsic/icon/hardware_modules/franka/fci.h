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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_H_

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/robot_state.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/hardware_module_interface.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hardware_modules/franka/fci.pb.h"
#include "intrinsic/icon/hardware_modules/franka/fci_robot_interface.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/realtime_status.h"

namespace intrinsic::fci {

struct CollisionBehavior {
  std::array<double, 7> lower_torque_thresholds_acceleration{};
  std::array<double, 7> upper_torque_thresholds_acceleration{};
  std::array<double, 7> lower_torque_thresholds_nominal{};
  std::array<double, 7> upper_torque_thresholds_nominal{};
  std::array<double, 6> lower_force_thresholds_acceleration{};
  std::array<double, 6> upper_force_thresholds_acceleration{};
  std::array<double, 6> lower_force_thresholds_nominal{};
  std::array<double, 6> upper_force_thresholds_nominal{};
};

class FciHwModule final : public intrinsic::icon::HardwareModuleInterface {
 public:
  using RobotFactory = std::function<
      absl::StatusOr<std::unique_ptr<::intrinsic::franka::RobotInterface>>(
          const std::string&, ::franka::RealtimeConfig)>;

  FciHwModule() = default;
  explicit FciHwModule(RobotFactory robot_factory)
      : robot_factory_(std::move(robot_factory)) {}
  ~FciHwModule() override;

  static constexpr char kHwModuleTypeName[] = "FciHwModule";
  static constexpr int kNumJoints = 7;

  absl::Status Init(intrinsic::icon::HardwareModuleInitContext& init_context)
      override INTRINSIC_NON_REALTIME_ONLY;

  icon::RealtimeStatus Activate() override;

  icon::RealtimeStatus Deactivate() override;

  absl::Status EnableMotion() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status DisableMotion() override INTRINSIC_NON_REALTIME_ONLY;

  icon::RealtimeStatus Disabled() override INTRINSIC_CHECK_REALTIME_SAFE;

  absl::Status ClearFaults() override INTRINSIC_NON_REALTIME_ONLY;

  absl::Status Shutdown() override INTRINSIC_NON_REALTIME_ONLY;

  icon::RealtimeStatus ReadStatus() override INTRINSIC_CHECK_REALTIME_SAFE;

  icon::RealtimeStatus ApplyCommand() override INTRINSIC_CHECK_REALTIME_SAFE;

  enum class ControlState {
    kUninit,
    kZeroTorque,
    kTorque,
  };

 private:
  static_assert(std::atomic<bool>::is_always_lock_free,
                "std::atomic<bool> must be lock-free for realtime safety.");

  void UpdateLatestStatus(const icon::RealtimeStatus& status)
      INTRINSIC_CHECK_REALTIME_SAFE;

  ::franka::Torques CyclicTorqueCallback(
      const std::function<bool()>& is_exit_requested,
      const ::franka::RobotState& robot_state,
      ::franka::Duration duration) INTRINSIC_CHECK_REALTIME_SAFE;

  //////////////////////////////////////////////////////////////////////////////
  // Config data that should not change after Init().
  //////////////////////////////////////////////////////////////////////////////
  intrinsic_proto::icon::FciConfig config_;
  std::optional<CollisionBehavior> collision_behavior_;

  //////////////////////////////////////////////////////////////////////////////
  // Hardware module interfaces.
  //////////////////////////////////////////////////////////////////////////////
  // These fields contain the data read from hw and communicated up to the
  // controller.
  icon::MutableHardwareInterfaceHandle<intrinsic_fbs::JointPositionState>
      joint_position_state_;
  icon::MutableHardwareInterfaceHandle<intrinsic_fbs::JointVelocityState>
      joint_velocity_state_;
  // Set to zero.
  icon::MutableHardwareInterfaceHandle<intrinsic_fbs::JointAccelerationState>
      joint_acceleration_state_;
  icon::MutableHardwareInterfaceHandle<intrinsic_fbs::JointTorqueState>
      joint_torque_state_;
  // The first derivative of torque is available but not used.

  // These fields contain the data written by the controller and passed down to
  // the hardware.
  icon::HardwareInterfaceHandle<intrinsic_fbs::JointTorqueCommand>
      joint_torque_command_;

  //////////////////////////////////////////////////////////////////////////////
  // Data interchange between control thread, realtime loop, and non-RT calls.
  //////////////////////////////////////////////////////////////////////////////
  // Since the Franka's clock is not quite realtime (misses ticks here and
  // there), we separate it from ICON by running it on its own thread. The
  // lock-free SPSC AsyncBuffers below pass data between the libfranka control
  // thread and the ICON realtime loop thread.
  struct RobotStateWrapper {
    icon::RealtimeStatus error;
    ::franka::RobotState robot_state;  // Only valid if error is ok.
    Time time;
  };
  ::intrinsic::AsyncBuffer<std::optional<RobotStateWrapper>>
      robot_state_buffer_;

  struct Command {
    Time last_updated_time;
    std::array<double, kNumJoints> values;
  };
  ::intrinsic::AsyncBuffer<std::optional<Command>> command_buffer_;

  // Passes the latest ReadStatus() result from the ICON RT thread to non-RT
  // ClearFaults() without locks or data races.
  ::intrinsic::AsyncBuffer<icon::RealtimeStatus> latest_status_buffer_;
  // Cached on the ICON RT thread to avoid redundant buffer commits.
  icon::RealtimeStatus last_read_status_ = icon::OkStatus();

  //////////////////////////////////////////////////////////////////////////////
  // State owned by the Franka control thread (reset on Activate() before the
  // control thread starts).
  //////////////////////////////////////////////////////////////////////////////
  // The current control state determined by whether a fresh command is active.
  ControlState prev_state_ = ControlState::kUninit;

  std::atomic<bool> is_activated_{false};

  //////////////////////////////////////////////////////////////////////////////
  // Robot interface (declared last so it is stopped and destroyed before any
  // buffers or state referenced by the control thread).
  //////////////////////////////////////////////////////////////////////////////
  RobotFactory robot_factory_;
  std::unique_ptr<::intrinsic::franka::RobotInterface> fci_robot_;
};

}  // namespace intrinsic::fci

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_H_
