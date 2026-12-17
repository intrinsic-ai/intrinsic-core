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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_ROBOT_CONTROL_BOX_SETUP_STATE_MACHINE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_ROBOT_CONTROL_BOX_SETUP_STATE_MACHINE_H_

#include <atomic>
#include <cassert>

#include "intrinsic/icon/testing/realtime_annotations.h"

namespace intrinsic::icon {

// A thread-safe state machine that allows us to switch in between the
// different states and makes sure that only one control box setup is run at a
// time and that an update can't be run while the robot is moving.
class RobotControlBoxSetupStateMachine {
 public:
  enum class State {
    IDLE = 0,
    MOTION_ENABLED = 1,
    ROBOT_CONTROL_BOX_SETUP = 2
  };

  explicit RobotControlBoxSetupStateMachine(State state = State::IDLE);

  RobotControlBoxSetupStateMachine(
      const RobotControlBoxSetupStateMachine& other) = delete;
  RobotControlBoxSetupStateMachine& operator=(
      const RobotControlBoxSetupStateMachine& other) = delete;
  RobotControlBoxSetupStateMachine(RobotControlBoxSetupStateMachine&& other) =
      delete;
  RobotControlBoxSetupStateMachine& operator=(
      RobotControlBoxSetupStateMachine&& other) = delete;

  // Switch the state of the machine to the target state. Returns true if the
  // state was successfully switched, false otherwise.
  [[nodiscard]] bool TransitionTo(State target_state)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Returns the current state of the state machine.
  [[nodiscard]] State GetState() const INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  std::atomic<State> state_;
  static_assert(decltype(state_)::is_always_lock_free);
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_ROBOT_CONTROL_BOX_SETUP_STATE_MACHINE_H_
