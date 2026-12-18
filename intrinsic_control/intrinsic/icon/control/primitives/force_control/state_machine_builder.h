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

#ifndef INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_STATE_MACHINE_BUILDER_H_
#define INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_STATE_MACHINE_BUILDER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/util/thread/concurrent_queue.h"

namespace intrinsic::icon::force_primitive {

struct StateMachineConfig {
  std::string position_part_name;
  std::string force_torque_sensor_part_name;
  intrinsic_proto::icon::actions::proto::TaskParams task_params;
  intrinsic_proto::icon::ForceControlSettings force_control_settings;
};

class ExecutionError {
 public:
  constexpr static uint32_t kMinCustomErrorCode = 10100;
  constexpr static uint32_t kMaxCustomErrorCode = 10110;
  constexpr static uint32_t kInstabilityDetectedErrorCode = 10200;

  ExecutionError() = delete;
  ExecutionError(absl::string_view state_name, absl::string_view error_message)
      : state_name_(state_name), error_message_(error_message) {}

  absl::string_view state_name() const { return state_name_; }
  absl::string_view error_message() const { return error_message_; }
  std::optional<uint32_t> error_code() const { return error_code_; }
  // Sets the error code of the error. Returns an error if the error code is not
  // between kMinErrorCode and kMaxErrorCode.
  absl::Status SetErrorCode(uint32_t error_code);
  // Set the error code of the error to the reserved code for instability
  // detection, kInstabilityDetectedErrorCode.
  void SetInstabilityDetectedErrorCode();

 private:
  std::string state_name_;
  std::string error_message_;
  std::optional<uint32_t> error_code_;
};

using ErrorQueue = ConcurrentQueue<ExecutionError>;

constexpr char kTareActionName[] = "icon.tare";
constexpr char kFinalStopActionName[] = "icon.final_stop";

struct StateMachineBuilderResult {
  // The index matches the ActionInstanceId. Always contains a tare action and a
  // stop action.
  std::vector<ActionDescriptor> action_descriptors;
  // Maps the given action name to the ActionInstanceId. Always contains
  // kTareActionName and kFinalStopActionName.
  absl::flat_hash_map<std::string, ActionInstanceId> name_to_id;
  std::unique_ptr<ErrorQueue> error_queue;

  // Retrieves the ActionInstanceId of an action by name.
  absl::StatusOr<ActionInstanceId> GetActionId(
      absl::string_view action_name) const;

  // Retrieves a pointer to the ActionDescriptor for a given action name.
  absl::StatusOr<ActionDescriptor*> GetActionDescriptor(
      absl::string_view action_name) ABSL_ATTRIBUTE_LIFETIME_BOUND;
};

// Builds the ICON actions and reactions for the given state machine.
//
// The `final_state_done` handle is triggered when the final state is reached.
//
// The `error_queue` in the returned StateMachineBuilderResult has to outlife
// the session where the action descriptors are added to. A common setup look
// like this:
//
// ```
// INTR_ASSIGN_OR_RETURN(
//     StateMachineBuilderResult result,
//     BuildStateMachine(state_machine, config, final_state_done));
// {
//     INTR_ASSIGN_OR_RETURN(std::shared_ptr<icon::Session> session,
//                          StartSession(...));
//
//     INTR_ASSIGN_OR_RETURN(std::vector<icon::Action> actions,
//                          session->AddActions(result.action_descriptors));
// }
// result.error_queue->Close();
//
//
// Returns an error if the state machine is invalid.
absl::StatusOr<StateMachineBuilderResult> BuildStateMachine(
    const intrinsic_proto::force::StateMachine& state_machine,
    const StateMachineConfig& config, const ReactionHandle& final_state_done,
    const absl::flat_hash_map<std::string, std::function<void()>>&
        transition_callbacks = {});

}  // namespace intrinsic::icon::force_primitive

#endif  // INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_STATE_MACHINE_BUILDER_H_
