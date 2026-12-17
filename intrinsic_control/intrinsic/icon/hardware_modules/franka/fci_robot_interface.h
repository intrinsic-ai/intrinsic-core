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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_INTERFACE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_INTERFACE_H_

#include <array>
#include <functional>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/lowpass_filter.h"
#include "franka/robot_state.h"
#include "intrinsic/icon/utils/realtime_status.h"

namespace intrinsic {
namespace franka {

// Interface that abstracts the control of the Franka robot
// (franka/robot.h) for easier mocking.
// Catches the exceptions of libfranka and returns absl::Status instead.
class RobotInterface {
 public:
  /**
   * Runs automatic error recovery on the robot.
   *
   * Automatic error recovery e.g. resets the robot after a collision occurred.
   */
  virtual absl::Status automaticErrorRecovery() = 0;

  /**
   * Changes the collision behavior.
   *
   * Set separate torque and force boundaries for acceleration/deceleration and
   * constant velocity movement phases.
   *
   * Forces or torques between lower and upper threshold are shown as contacts
   * in the RobotState. Forces or torques above the upper threshold are
   * registered as collision and cause the robot to stop moving.
   *
   * \param lower_torque_thresholds_acceleration Contact torque thresholds
   * during acceleration/deceleration in [Nm].
   * \param upper_torque_thresholds_acceleration Collision torque thresholds
   * during acceleration/deceleration in [Nm].
   * \param lower_torque_thresholds_nominal Contact torque thresholds in [Nm].
   * \param upper_torque_thresholds_nominal Collision torque thresholds in [Nm].
   * \param lower_force_thresholds_acceleration Contact force thresholds
   * during acceleration/deceleration in [N].
   * \param upper_force_thresholds_acceleration Collision force thresholds
   * during acceleration/deceleration in [N].
   * \param lower_force_thresholds_nominal Contact force thresholds in [N].
   * \param upper_force_thresholds_nominal Collision force thresholds in [N].
   *
   * @see RobotState::cartesian_contact
   * @see RobotState::cartesian_collision
   * @see RobotState::joint_contact
   * @see RobotState::joint_collision
   * @see Robot::automaticErrorRecovery for performing a reset after a
   * collision.
   */
  virtual absl::Status setCollisionBehavior(
      const std::array<double, 7>& lower_torque_thresholds_acceleration,
      const std::array<double, 7>& upper_torque_thresholds_acceleration,
      const std::array<double, 7>& lower_torque_thresholds_nominal,
      const std::array<double, 7>& upper_torque_thresholds_nominal,
      const std::array<double, 6>& lower_force_thresholds_acceleration,
      const std::array<double, 6>& upper_force_thresholds_acceleration,
      const std::array<double, 6>& lower_force_thresholds_nominal,
      const std::array<double, 6>& upper_force_thresholds_nominal) = 0;

  /**
   * Waits for a robot state update and returns it.
   *
   * Cannot be executed while a control or motion generator loop is running.
   *
   * \returns The Current robot state.
   *
   * @see Robot::read for a way to repeatedly receive the robot state.
   */
  virtual absl::StatusOr<::franka::RobotState> readOnce() = 0;

  /**
   * Starts a control loop for sending joint-level torque commands.
   *
   * Sets realtime priority for the current thread.
   * Cannot be executed while another control or motion generator loop is
   * active.
   *
   * \param control_callback Callback function providing joint-level torque
   * commands. See @ref callback-docs "here" for more details. \param limit_rate
   * True if rate limiting should be activated. True by default. This could
   * distort your motion! \param cutoff_frequency Cutoff frequency for a first
   * order low-pass filter applied on the user commanded signal. Set to
   * franka::kMaxCutoffFrequency to disable.
   *
   * @see Robot::Robot to change behavior if realtime priority cannot be set.
   */
  virtual absl::Status StartControl(
      std::function<::franka::Torques(const std::function<bool()>&,
                                      const ::franka::RobotState&,
                                      ::franka::Duration)>
          control_callback,
      std::function<void(icon::RealtimeStatus error)> error_callback = nullptr,
      bool limit_rate = true,
      double cutoff_frequency = ::franka::kMaxCutoffFrequency) = 0;

  // Stops the active control loop of the robot.
  virtual absl::Status Stop() = 0;

  virtual ~RobotInterface() = default;
};
}  // namespace franka
}  // namespace intrinsic
#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_INTERFACE_H_
