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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_WRAPPER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_WRAPPER_H_

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/lowpass_filter.h"
#include "franka/robot.h"
#include "franka/robot_state.h"
#include "intrinsic/icon/hardware_modules/franka/fci_robot_interface.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"

namespace intrinsic {
namespace franka {

// Wraps the robot implementation of libfranka.
// The added indirection is needed for gmock.
class RobotWrapper final : public RobotInterface {
 public:
  static absl::StatusOr<std::unique_ptr<RobotWrapper>> Create(
      const std::string& franka_address,
      ::franka::RealtimeConfig realtime_config =
          ::franka::RealtimeConfig::kEnforce,
      ThreadOptions control_thread_options = ThreadOptions());

  explicit RobotWrapper(::franka::Robot robot,
                        ThreadOptions control_thread_options = ThreadOptions())
      : fci_robot_(std::move(robot)),
        control_thread_options_(std::move(control_thread_options)) {
    // libfranka allocates during control loop setup/teardown (TCP Move
    // commands, logging, exceptions). Steady-state CyclicTorqueCallback() is
    // still verified allocation-free via fci_test_malloc.
    control_thread_options_.SetName("Franka control").SetMallocGuarded(false);
  }

  ~RobotWrapper() override;

  absl::Status automaticErrorRecovery() override;

  absl::Status setCollisionBehavior(
      const std::array<double, 7>& lower_torque_thresholds_acceleration,
      const std::array<double, 7>& upper_torque_thresholds_acceleration,
      const std::array<double, 7>& lower_torque_thresholds_nominal,
      const std::array<double, 7>& upper_torque_thresholds_nominal,
      const std::array<double, 6>& lower_force_thresholds_acceleration,
      const std::array<double, 6>& upper_force_thresholds_acceleration,
      const std::array<double, 6>& lower_force_thresholds_nominal,
      const std::array<double, 6>& upper_force_thresholds_nominal) override;

  absl::StatusOr<::franka::RobotState> readOnce() override;

  // Torques
  absl::Status StartControl(
      std::function<::franka::Torques(const std::function<bool()>&,
                                      const ::franka::RobotState&,
                                      ::franka::Duration)>
          control_callback,
      std::function<void(icon::RealtimeStatus error)> error_callback = nullptr,
      bool limit_rate = true,
      double cutoff_frequency = ::franka::kMaxCutoffFrequency) override;

  // Stops the internal thread.
  absl::Status Stop() override;

 private:
  static_assert(std::atomic<bool>::is_always_lock_free,
                "std::atomic<bool> must be lock-free for realtime safety.");

  ::franka::Robot fci_robot_;
  ThreadOptions control_thread_options_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> control_thread_had_error_{false};
  Thread control_thread_;
};
}  // namespace franka
}  // namespace intrinsic

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FRANKA_FCI_ROBOT_WRAPPER_H_
