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

#include "intrinsic/icon/control/primitives/force_control/state_machine_builder.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "gloop/util/gtl/iterator_adaptors.h"
#include "intrinsic/icon/actions/cartesian_admittance_info.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/stop_info.h"
#include "intrinsic/icon/actions/tare_force_torque_sensor_info.h"
#include "intrinsic/icon/cc_client/client_utils.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/common/builtins.h"
#include "intrinsic/icon/common/id_types.h"
#include "intrinsic/icon/control/primitives/force_control/condition_builder.h"
#include "intrinsic/icon/control/primitives/force_control/force_primitive_utils.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon::force_primitive {

using ::intrinsic_proto::force::StateMachine;
using ::intrinsic_proto::force::Transition;

inline const ActionInstanceId kTareActionId(0);
inline const ActionInstanceId kFinalStopActionId(1);

namespace {

// Returns a map of state names to action ids.
// Returns an error if two states in state_machine have the same name.
absl::StatusOr<absl::flat_hash_map<std::string, ActionInstanceId>>
CreateStateToIdMap(const StateMachine& state_machine) {
  // Use action ids after the hardcoded IDs.
  int next_action_id = kFinalStopActionId.value() + 1;

  absl::flat_hash_map<std::string, ActionInstanceId> name_to_action_id;

  for (const auto& state : state_machine.states()) {
    bool inserted =
        name_to_action_id
            .try_emplace(state.name(), ActionInstanceId(next_action_id++))
            .second;
    if (!inserted) {
      return absl::InvalidArgumentError(
          absl::StrCat("State '", state.name(), "' is defined twice."));
    }
    LOG(INFO) << "Using state name: '" << state.name()
              << "' with action id: " << name_to_action_id[state.name()];
  }
  return name_to_action_id;
}

std::string AllStatesString(
    const absl::flat_hash_map<std::string, ActionInstanceId>&
        name_to_action_id) {
  return absl::StrCat("Available states: ",
                      absl::StrJoin(gtl::key_view(name_to_action_id), ", "));
}

// Returns the name and the action id of the next state. The next state is
// either the final state or a user defined state.
absl::StatusOr<std::pair<std::string, ActionInstanceId>> NextState(
    const Transition& transition,
    const absl::flat_hash_map<std::string, ActionInstanceId>& name_to_action_id,
    absl::string_view from_state_name) {
  ActionInstanceId next_state_id;
  std::string to_state_name;

  if (transition.has_to_final_state() || transition.has_to_error()) {
    next_state_id = kFinalStopActionId;
    to_state_name = kFinalStopActionName;
  } else if (transition.has_to_state()) {
    to_state_name = transition.to_state();
    auto next_state_it = name_to_action_id.find(to_state_name);
    if (next_state_it == name_to_action_id.end()) {
      return absl::InvalidArgumentError(
          absl::StrCat("Cannot transition from '", from_state_name, "' to '",
                       to_state_name, "' as the latter is not defined. ",
                       AllStatesString(name_to_action_id)));
    }
    next_state_id = next_state_it->second;
  } else {
    return absl::InvalidArgumentError(absl::StrCat(
        "Transition from '", from_state_name, "' has no destination."));
  }
  return std::make_pair(to_state_name, next_state_id);
}
}  // namespace

absl::Status ExecutionError::SetErrorCode(uint32_t error_code) {
  if (error_code < kMinCustomErrorCode || error_code > kMaxCustomErrorCode) {
    return absl::InvalidArgumentError(
        absl::StrCat("Error code ", error_code, " is not between ",
                     kMinCustomErrorCode, " and ", kMaxCustomErrorCode, "."));
  }
  error_code_ = error_code;
  return absl::OkStatus();
}

void ExecutionError::SetInstabilityDetectedErrorCode() {
  error_code_ = kInstabilityDetectedErrorCode;
}

absl::StatusOr<StateMachineBuilderResult> BuildStateMachine(
    const intrinsic_proto::force::StateMachine& state_machine,
    const StateMachineConfig& config, const ReactionHandle& final_state_done,
    const absl::flat_hash_map<std::string, std::function<void()>>&
        transition_callbacks) {
  StateMachineBuilderResult result;
  result.error_queue = std::make_unique<ErrorQueue>(0);
  ErrorQueue& error_queue = *result.error_queue;
  INTR_ASSIGN_OR_RETURN(
      (absl::flat_hash_map<std::string, ActionInstanceId> name_to_action_id),
      CreateStateToIdMap(state_machine));
  // TODO(b/390558754): Add a check that the final state can be reached from the
  // start state.

  if (state_machine.start_state().empty()) {
    return absl::InvalidArgumentError("Start state not set.");
  }
  auto start_state_it = name_to_action_id.find(state_machine.start_state());
  if (start_state_it == name_to_action_id.end()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Start state '", state_machine.start_state(),
                     "' not found. ", AllStatesString(name_to_action_id)));
  }
  ActionInstanceId start_state_id = start_state_it->second;

  std::vector<ActionDescriptor>& action_descriptors = result.action_descriptors;

  // Always start the skill with a tare action.
  action_descriptors.push_back(
      ActionDescriptor(TareForceTorqueSensorInfo::kActionTypeName,
                       kTareActionId, config.force_torque_sensor_part_name)
          .WithFixedParams(TareForceTorqueSensorInfo::FixedParams())
          .WithReaction(
              ReactionDescriptor(IsDone()).WithRealtimeActionOnCondition(
                  start_state_id)));

  // Always end the skill with a force stop action, wait for it to settle, and
  // then a final joint stop action. All other actions added to this skill
  // should transition to the force stop action.
  // TODO(b/379842997): Check if we really need the force stop action.

  action_descriptors.push_back(
      ActionDescriptor(kStopAction, kFinalStopActionId,
                       config.position_part_name)
          .WithReaction(ReactionDescriptor(IsTrue(StopInfo::kIsSettled))
                            .WithHandle(final_state_done)
                            .WithWatcherOnCondition([]() {
                              LOG(INFO) << "Final action is done.";
                            })));

  for (const auto& state : state_machine.states()) {
    // Create the action descriptor. The action behavior is defined by the
    // force primitive which only needs to be passed from the skill parameters
    // to the action parameters.
    intrinsic_proto::icon::actions::proto::ForcePrimitiveFixedParams
        action_params;
    *action_params.mutable_task_params() = config.task_params;
    *action_params.mutable_force_control_settings() =
        config.force_control_settings;
    INTR_RETURN_IF_ERROR(
        SetForcePrimitive(state.force_primitive(), action_params));

    // Enables the reference lowpass filter only for first action as this avoids
    // control errors if the action is switched when the tool is already in
    // contact.
    action_params.set_disable_reference_lowpass_filter(
        state.name() != state_machine.start_state());

    auto it = name_to_action_id.find(state.name());
    if (it == name_to_action_id.end()) {
      // This should never happen.
      return absl::InternalError(
          absl::StrCat("State '", state.name(), "' not found."));
    }
    const ActionInstanceId action_id = it->second;
    INTR_ASSIGN_OR_RETURN(const std::string action_type_name,
                          GetActionTypeName(state.force_primitive()));
    ActionDescriptor action_descriptor =
        ActionDescriptor(
            action_type_name, action_id,
            {{CartesianAdmittanceInfo::kArmSlotName, config.position_part_name},
             {CartesianAdmittanceInfo::kForceTorqueSlotName,
              config.force_torque_sensor_part_name}})
            .WithFixedParams(action_params);

    // Create the reactions for the action.
    for (const Transition& transition : state.transitions()) {
      absl::string_view from_state_name = state.name();
      INTR_ASSIGN_OR_RETURN(
          (auto [to_state_name, next_state_id]),
          NextState(transition, name_to_action_id, from_state_name));

      INTR_ASSIGN_OR_RETURN(
          Condition condition,
          BuildCondition(transition.condition(), state.force_primitive(),
                         config.force_control_settings));

      ReactionDescriptor reaction_descriptor(condition);
      reaction_descriptor.WithRealtimeActionOnCondition(next_state_id);

      std::function<void()> external_callback;
      if (transition.has_name()) {
        auto callback_it = transition_callbacks.find(transition.name());
        if (callback_it != transition_callbacks.end()) {
          external_callback = callback_it->second;
        }
      }

      reaction_descriptor.WithWatcherOnCondition(
          [from_state_name, to_state_name, external_callback]() {
            LOG(INFO) << "Switching from state: " << from_state_name
                      << " to state: " << to_state_name;
            if (external_callback) {
              external_callback();
            }
          });
      if (transition.has_to_error()) {
        ExecutionError execution_error(from_state_name,
                                       transition.to_error().error_message());

        if (transition.to_error().has_error_code()) {
          INTR_RETURN_IF_ERROR(
              execution_error.SetErrorCode(transition.to_error().error_code()));
        }
        reaction_descriptor.WithWatcherOnCondition(
            [&error_queue, execution_error = std::move(execution_error)]() {
              if (absl::Status status = error_queue.Enqueue(execution_error);
                  !status.ok()) {
                // Can only fail if the queue is closed or full which should not
                // happen. In that case the skill would still finish early but
                // succeed.
                LOG(ERROR) << "Failed to enqueue error: " << status
                           << "; State: " << execution_error.state_name()
                           << " failed with error: "
                           << execution_error.error_message();
              }
            });
      }
      action_descriptor.WithReaction(reaction_descriptor);
    }

    action_descriptors.push_back(action_descriptor);
  }

  result.name_to_id = name_to_action_id;

  if (auto [it, inserted] =
          result.name_to_id.insert({kTareActionName, kTareActionId});
      !inserted) {
    return absl::AlreadyExistsError(
        absl::StrCat("The state name '", kTareActionName,
                     "' is reserved, do not use it for custom states."));
  }
  if (auto [it, inserted] =
          result.name_to_id.insert({kFinalStopActionName, kFinalStopActionId});
      !inserted) {
    return absl::AlreadyExistsError(
        absl::StrCat("The state name '", kFinalStopActionName,
                     "' is reserved, do not use it for custom states."));
  }

  return result;
}

absl::StatusOr<ActionInstanceId> StateMachineBuilderResult::GetActionId(
    absl::string_view action_name) const {
  auto it = name_to_id.find(action_name);
  if (it == name_to_id.end()) {
    return absl::NotFoundError(
        absl::StrCat("Action '", action_name, "' not found in state machine."));
  }
  return it->second;
}

absl::StatusOr<ActionDescriptor*>
StateMachineBuilderResult::GetActionDescriptor(absl::string_view action_name) {
  INTR_ASSIGN_OR_RETURN(const ActionInstanceId action_id,
                        GetActionId(action_name));

  for (auto& descriptor : action_descriptors) {
    if (descriptor.Id() == action_id) {
      return &descriptor;
    }
  }
  return absl::NotFoundError(
      absl::StrCat("Action descriptor '", action_name, "' not found in list."));
}

}  // namespace intrinsic::icon::force_primitive
