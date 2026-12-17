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

#include "intrinsic/icon/hardware_modules/robot_control_box_setup_state_machine.h"

#include "intrinsic/icon/utils/log.h"

namespace intrinsic::icon {

RobotControlBoxSetupStateMachine::RobotControlBoxSetupStateMachine(
    const State state)
    : state_{state} {}

bool RobotControlBoxSetupStateMachine::TransitionTo(const State target_state) {
  switch (target_state) {
    case State::IDLE: {
      // We are always allowed to switch to idle.
      state_.store(State::IDLE);
      return true;
    }
    case State::MOTION_ENABLED: {
      // We are only allowed to start moving in case we are currently in idle.
      State motion_state{State::IDLE};
      if (state_.compare_exchange_strong(motion_state, State::MOTION_ENABLED)) {
        return true;
      } else {
        if (motion_state == State::MOTION_ENABLED) {
          INTRINSIC_RT_LOG(WARNING)
              << "RobotControlBoxSetupStateMachine: Redundant transition to "
                 "MOTION_ENABLED. This indicates that the hardware "
                 "module uses the state machine incorrectly!";
        }
        // Allowing a transition between MOTION_ENABLED and MOTION_ENABLED helps
        // avoiding deadlocks in case the hardware module uses the state machine
        // incorrectly. Even in this case we want to make sure that the hardware
        // module is still usable.
        return (motion_state == State::MOTION_ENABLED);
      }
    }
    case State::ROBOT_CONTROL_BOX_SETUP: {
      // We are only allowed to issue an update in case we are currently in
      // idle, a second contemporary update is not allowed.
      State expected{State::IDLE};
      return state_.compare_exchange_strong(expected,
                                            State::ROBOT_CONTROL_BOX_SETUP);
    }
    default: {
      return false;
    }
  }
}

RobotControlBoxSetupStateMachine::State
RobotControlBoxSetupStateMachine::GetState() const {
  return state_.load();
}

}  // namespace intrinsic::icon
