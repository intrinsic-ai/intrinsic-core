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

#include "intrinsic/executive/clips/cc/tracing.h"

#include <cstdint>
#include <functional>
#include <string>

#include "absl/base/nullability.h"
#include "absl/base/thread_annotations.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "intrinsic/executive/clips_cpp/environment.h"
#include "intrinsic/executive/clips_cpp/fact.h"
#include "intrinsic/executive/clips_cpp/protobuf.h"
#include "intrinsic/executive/clips_cpp/trace_span_manager.h"
#include "intrinsic/executive/clips_cpp/value.h"
#include "intrinsic/executive/proto/behavior_call.pb.h"
#include "intrinsic/executive/proto/behavior_tree.pb.h"
#include "intrinsic/util/status/return.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"
#include "opentelemetry/trace/span_metadata.h"

namespace intrinsic::executive {

namespace {

absl::StatusOr<clips::TraceSpanReferenceId> GetSpanIdFromSlot(
    const clips::Fact& fact, absl::string_view slot_name) {
  INTR_ASSIGN_OR_RETURN(clips::Value span_id_val,
                        fact.GetSlotValue(std::string(slot_name)));
  INTR_ASSIGN_OR_RETURN(int64_t span_id, span_id_val.GetInteger());
  clips::TraceSpanReferenceId span_reference_id(span_id);
  return span_reference_id;
}

void LogAndIgnoreError(const absl::Status& st) {
  if (!st.ok()) {
    LOG(ERROR) << st;
  }
}

absl::StatusOr<clips::TraceSpanReferenceId> GetExecutionSpanByOperationName(
    clips::Environment* absl_nonnull env, absl::string_view operation_name)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_ASSIGN_OR_RETURN(
      clips::Fact operation_fact,
      env->GetUniqueFact("operation-envelope", {{"name", operation_name}}));
  return GetSpanIdFromSlot(operation_fact, "span-reference-id");
}

absl::StatusOr<clips::TraceSpanReferenceId> GetExecutionSpanByTree(
    clips::Environment* absl_nonnull env, const clips::Fact& tree_fact)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_ASSIGN_OR_RETURN(clips::Value tree_operation_name,
                        tree_fact.GetSlotValue("operation-name"));
  INTR_ASSIGN_OR_RETURN(std::string operation_name,
                        tree_operation_name.GetString());
  return GetExecutionSpanByOperationName(env, operation_name);
}

// Create the name for a node span given the node's name, type and possibly
// the action-name for task nodes.
std::string CreateNodeSpanName(absl::string_view node_name,
                               absl::string_view node_type,
                               absl::string_view action_name) {
  // Spans always identify the node type
  std::string span_name = std::string(node_type);
  if (!span_name.empty()) {
    // capitalize the name, e.g., sequence -> Sequence
    span_name[0] = absl::ascii_toupper(span_name[0]);
  }
  // For Task nodes: Append the action name to the span name
  if (!action_name.empty()) {
    absl::StrAppend(&span_name, " (", action_name, ")");
  }
  // If a node name is set, include it in the span name
  if (!node_name.empty()) {
    absl::StrAppend(&span_name, " \"", node_name, "\"");
  }
  return span_name;
}

}  // namespace

absl::StatusOr<clips::TraceSpanReferenceId> StartNodeSpan(
    clips::Environment* absl_nonnull env,
    clips::ProtobufManager* absl_nonnull proto_mgr,
    clips::TraceSpanManager* absl_nonnull span_mgr, NodeSpanInputs inputs)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_ASSIGN_OR_RETURN(
      clips::TraceSpanReferenceId execution_span_id,
      GetExecutionSpanByOperationName(env, inputs.operation_name));
  // No execution span -> any span ID would be meaningless
  if (execution_span_id ==
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    return absl::FailedPreconditionError("Execution span does not exist");
  }

  // Trying to start a span, but there is already one running
  if (inputs.current_node_span_id !=
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    std::string message = absl::StrFormat(
        "Starting a node span had an active tracing "
        "span with id %d. The span will be ended by force.",
        inputs.current_node_span_id.value());
    LOG(ERROR) << message;
    LogAndIgnoreError(
        span_mgr->EndSpan(inputs.current_node_span_id,
                          opentelemetry::trace::StatusCode::kError, message));
  }

  // There is an execution span, thus we expect a valid parent span
  if (inputs.parent_span_id ==
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    return absl::FailedPreconditionError(
        absl::StrFormat("Invalid parent span for node with id %d in %s",
                        inputs.node_id, inputs.tree_id));
  }

  // All information to be able to create a node span is available. Now gather
  // additional attributes to attach to the span.
  std::string action_name;
  int64_t action_id = 0;
  std::string action_prototype_plan_id;
  std::string action_plan_id;
  if (inputs.node_type == clips::Symbol("TASK")) {
    if (!inputs.task_action_skill_id.empty()) {
      action_name = std::move(inputs.task_action_skill_id);
      action_id = inputs.task_action_id;
      if (inputs.task_action_prototype_plan_id != clips::Symbol::Nil()) {
        action_prototype_plan_id =
            inputs.task_action_prototype_plan_id.ToString();
      }
    } else {
      // Fallback for nodes asserted without cached prototype metadata (e.g. in
      // unit tests that construct behavior-tree-node facts manually).
      if (inputs.task_action_prototype_uid != clips::Symbol::Nil()) {
        absl::StatusOr<clips::Fact> plan_action_fact = env->GetUniqueFact(
            "plan-action", {{"uid", inputs.task_action_prototype_uid}});
        if (plan_action_fact.ok()) {
          INTR_ASSIGN_OR_RETURN(clips::Value action_name_val,
                                plan_action_fact->GetSlotValue("skill-id"));
          INTR_ASSIGN_OR_RETURN(action_name, action_name_val.GetString());
          INTR_ASSIGN_OR_RETURN(clips::Value action_id_val,
                                plan_action_fact->GetSlotValue("id"));
          INTR_ASSIGN_OR_RETURN(action_id, action_id_val.GetInteger());
          INTR_ASSIGN_OR_RETURN(clips::Value action_prototype_plan_id_val,
                                plan_action_fact->GetSlotValue("plan-id"));
          INTR_ASSIGN_OR_RETURN(
              action_prototype_plan_id,
              action_prototype_plan_id_val.GetSymbolAsString());
        }
      }

      if (inputs.behavior_call_instance_uid != clips::Symbol::Nil()) {
        absl::StatusOr<clips::Fact> behavior_call_instance_fact =
            env->GetUniqueFact("behavior-call-instance",
                               {{"uid", inputs.behavior_call_instance_uid}});
        if (behavior_call_instance_fact.ok()) {
          INTR_ASSIGN_OR_RETURN(clips::Value behavior_call_prototype_proto_val,
                                behavior_call_instance_fact->GetSlotValue(
                                    "behavior-call-prototype-proto"));
          INTR_ASSIGN_OR_RETURN(int64_t behavior_call_prototype_proto_id,
                                behavior_call_prototype_proto_val.GetInteger());
          INTR_ASSIGN_OR_RETURN(
              clips::Value skill_id_val,
              proto_mgr->GetFieldValue(
                  clips::ProtoMessageId(behavior_call_prototype_proto_id),
                  "skill_id"));
          INTR_ASSIGN_OR_RETURN(action_name, skill_id_val.GetString());
        }
      }
    }

    action_plan_id = std::move(inputs.action_plan_id);
  }

  std::string node_type_lower = inputs.node_type.ToString();
  absl::AsciiStrToLower(&node_type_lower);
  // For subtree nodes: Choose the name of the subtree, if set
  if (inputs.node_name.empty() &&
      inputs.node_type == clips::Symbol("SUB-TREE") &&
      inputs.sub_tree_id != clips::Symbol::Nil()) {
    INTR_ASSIGN_OR_RETURN(
        clips::Fact sub_tree_fact,
        env->GetUniqueFact("behavior-tree", {{"id", inputs.sub_tree_id}}));
    INTR_ASSIGN_OR_RETURN(clips::Value sub_tree_name_val,
                          sub_tree_fact.GetSlotValue("name"));
    INTR_ASSIGN_OR_RETURN(inputs.node_name, sub_tree_name_val.GetString());
  }

  std::string span_name =
      CreateNodeSpanName(inputs.node_name, node_type_lower, action_name);

  INTR_ASSIGN_OR_RETURN(
      clips::TraceSpanReferenceId node_span_id,
      span_mgr->StartSpan(span_name, node_type_lower, inputs.parent_span_id),
      _ << "Failed to start span for node with id " << inputs.node_id << " in "
        << inputs.tree_id);

  if (!inputs.node_name.empty()) {
    LogAndIgnoreError(span_mgr->AddSpanAttribute(node_span_id, "bt_node_name",
                                                 inputs.node_name));
  }
  if (!action_name.empty()) {
    LogAndIgnoreError(
        span_mgr->AddSpanAttribute(node_span_id, "action_name", action_name));
    LogAndIgnoreError(
        span_mgr->AddSpanAttribute(node_span_id, "skill_id", action_name));
  }
  if (action_id != 0) {
    LogAndIgnoreError(
        span_mgr->AddSpanAttribute(node_span_id, "action_id", action_id));
  }
  if (!action_prototype_plan_id.empty()) {
    LogAndIgnoreError(span_mgr->AddSpanAttribute(
        node_span_id, "action_prototype_plan_id", action_prototype_plan_id));
  }
  if (!action_plan_id.empty()) {
    LogAndIgnoreError(span_mgr->AddSpanAttribute(node_span_id, "action_plan_id",
                                                 action_plan_id));
  }
  LogAndIgnoreError(
      span_mgr->AddSpanAttribute(node_span_id, "bt_tree_id", inputs.tree_id));
  LogAndIgnoreError(
      span_mgr->AddSpanAttribute(node_span_id, "bt_node_id", inputs.node_id));

  return node_span_id;
}

absl::StatusOr<clips::TraceSpanReferenceId> StartNodeIterationSpan(
    clips::Environment* absl_nonnull env,
    clips::TraceSpanManager* absl_nonnull span_mgr, absl::string_view tree_id,
    uint32_t node_id, int iteration, absl::string_view operation_name,
    const clips::Symbol& node_type, absl::string_view node_name,
    clips::TraceSpanReferenceId parent_span_id,
    clips::TraceSpanReferenceId current_iteration_span_id)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_ASSIGN_OR_RETURN(clips::TraceSpanReferenceId execution_span_id,
                        GetExecutionSpanByOperationName(env, operation_name));
  // No execution span -> any span ID would be meaningless
  if (execution_span_id ==
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    return absl::FailedPreconditionError("Execution span does not exist");
  }

  // There is an execution span, thus we expect a valid parent span
  if (parent_span_id == clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    return absl::FailedPreconditionError(
        absl::StrFormat("Iteration: Invalid node span in node with id %d in %s",
                        node_id, tree_id));
  }

  // Trying to start a span, but there is already one running
  if (current_iteration_span_id !=
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    std::string message = absl::StrFormat(
        "Starting an iteration span had an active tracing "
        "span with id %d. The span will be ended by force.",
        current_iteration_span_id.value());
    LOG(ERROR) << message;
    LogAndIgnoreError(
        span_mgr->EndSpan(current_iteration_span_id,
                          opentelemetry::trace::StatusCode::kError, message));
  }

  std::string node_type_lower = node_type.ToString();
  absl::AsciiStrToLower(&node_type_lower);

  std::string span_name = CreateNodeSpanName(node_name, node_type_lower, "");

  absl::StrAppend(&node_type_lower, "-iteration");
  absl::StrAppend(&span_name, " (iteration)");

  INTR_ASSIGN_OR_RETURN(
      clips::TraceSpanReferenceId iteration_span_id,
      span_mgr->StartSpan(span_name, node_type_lower, parent_span_id),
      _ << "Failed to start span for node iteration with id " << node_id
        << " in " << tree_id);

  if (!node_name.empty()) {
    LogAndIgnoreError(span_mgr->AddSpanAttribute(iteration_span_id,
                                                 "bt_node_name", node_name));
  }
  LogAndIgnoreError(
      span_mgr->AddSpanAttribute(iteration_span_id, "iteration", iteration));
  return iteration_span_id;
}

absl::StatusOr<clips::TraceSpanReferenceId> StartTreeSpan(
    clips::Environment* absl_nonnull env,
    clips::TraceSpanManager* absl_nonnull span_mgr, absl::string_view tree_id,
    clips::TraceSpanReferenceId parent_span_id)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_ASSIGN_OR_RETURN(
      clips::Fact tree_fact,
      env->GetUniqueFact("behavior-tree", {{"id", clips::Symbol(tree_id)}}),
      _.LogError());

  INTR_ASSIGN_OR_RETURN(clips::TraceSpanReferenceId execution_span_id,
                        GetExecutionSpanByTree(env, tree_fact));
  // No execution span -> any span ID would be meaningless
  if (execution_span_id ==
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    return absl::FailedPreconditionError("Execution span does not exist");
  }

  // No parent span ID given, use execution span
  if (parent_span_id == clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    parent_span_id = execution_span_id;
  }

  INTR_ASSIGN_OR_RETURN(clips::TraceSpanReferenceId current_tree_span_id,
                        GetSpanIdFromSlot(tree_fact, "span-reference-id"));

  // Trying to start a span, but there is already one running
  if (current_tree_span_id !=
      clips::TraceSpanManager::kInvalidTraceSpanReferenceId) {
    std::string message = absl::StrFormat(
        "Starting a tree span had an active tracing "
        "span with id %d. The span will be ended by force.",
        current_tree_span_id.value());
    LOG(ERROR) << message;
    LogAndIgnoreError(
        span_mgr->EndSpan(current_tree_span_id,
                          opentelemetry::trace::StatusCode::kError, message));
  }

  INTR_ASSIGN_OR_RETURN(clips::Value tree_name_val,
                        tree_fact.GetSlotValue("name"));
  INTR_ASSIGN_OR_RETURN(std::string tree_name, tree_name_val.GetString());

  std::string span_name =
      absl::StrCat("Tree ", tree_name.empty() ? tree_id : tree_name);
  INTR_ASSIGN_OR_RETURN(
      clips::TraceSpanReferenceId tree_span_id,
      span_mgr->StartSpan(span_name, "tree", parent_span_id),
      _ << "Failed to start span for tree with id " << tree_id);
  if (!tree_name.empty()) {
    LogAndIgnoreError(
        span_mgr->AddSpanAttribute(tree_span_id, "bt_tree_name", tree_name));
  }
  if (!tree_id.empty()) {
    LogAndIgnoreError(
        span_mgr->AddSpanAttribute(tree_span_id, "bt_tree_id", tree_id));
  }

  return tree_span_id;
}

absl::Status AddClipsTracingFunctions(
    clips::Environment* absl_nonnull env,
    clips::ProtobufManager* absl_nonnull proto_mgr,
    clips::TraceSpanManager* absl_nonnull span_mgr)
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(env->mutex()) {
  INTR_RETURN_IF_ERROR(env->AddFunction(
      "tracing-cc-start-tree-span",
      std::function([env, span_mgr](const std::string& tree_id,
                                    int64_t parent_span_id) -> clips::Value {
        env->mutex()->AssertHeld();
        INTR_ASSIGN_OR_RETURN(
            clips::TraceSpanReferenceId tree_span_id,
            StartTreeSpan(env, span_mgr, tree_id,
                          clips::TraceSpanReferenceId(parent_span_id)),
            _.LogError().With(Return(clips::Value(
                clips::TraceSpanManager::kInvalidTraceSpanReferenceId
                    .value()))));

        return clips::Value(tree_span_id.value());
      })));
  INTR_RETURN_IF_ERROR(env->AddFunction(
      "tracing-cc-start-node-span",
      std::function([env, proto_mgr, span_mgr](
                        const std::string& tree_id, int64_t node_id,
                        int64_t parent_span_id, const clips::Symbol& node_type,
                        const std::string& node_name, int64_t current_span_id,
                        const clips::Values& metadata) -> clips::Value {
        env->mutex()->AssertHeld();
        if (metadata.size() != 8) {
          LOG(ERROR) << "tracing-cc-start-node-span expected 8 "
                        "metadata values, got "
                     << metadata.size();
          return clips::Value(
              clips::TraceSpanManager::kInvalidTraceSpanReferenceId.value());
        }
        auto unpack_and_start =
            [&]() -> absl::StatusOr<clips::TraceSpanReferenceId> {
          env->mutex()->AssertHeld();
          INTR_ASSIGN_OR_RETURN(std::string operation_name,
                                metadata[0].GetString());
          INTR_ASSIGN_OR_RETURN(std::string action_plan_id,
                                metadata[1].GetSymbolAsString());
          INTR_ASSIGN_OR_RETURN(std::string task_action_skill_id,
                                metadata[3].GetString());
          INTR_ASSIGN_OR_RETURN(int64_t task_action_id,
                                metadata[4].GetInteger());
          INTR_ASSIGN_OR_RETURN(clips::Symbol task_action_prototype_plan_id,
                                metadata[5].GetSymbol());
          NodeSpanInputs inputs{
              .tree_id = tree_id,
              .node_id = static_cast<uint32_t>(node_id),
              .node_type = node_type,
              .node_name = node_name,
              .current_node_span_id =
                  clips::TraceSpanReferenceId(current_span_id),
              .parent_span_id = clips::TraceSpanReferenceId(parent_span_id),
              .operation_name = std::move(operation_name),
              .action_plan_id = std::move(action_plan_id),
              .task_action_prototype_uid = metadata[2],
              .task_action_skill_id = std::move(task_action_skill_id),
              .task_action_id = task_action_id,
              .task_action_prototype_plan_id = task_action_prototype_plan_id,
              .behavior_call_instance_uid = metadata[6],
              .sub_tree_id = metadata[7],
          };
          return StartNodeSpan(env, proto_mgr, span_mgr, std::move(inputs));
        };
        INTR_ASSIGN_OR_RETURN(
            clips::TraceSpanReferenceId node_span_id, unpack_and_start(),
            _.LogError().With(Return(clips::Value(
                clips::TraceSpanManager::kInvalidTraceSpanReferenceId
                    .value()))));

        return clips::Value(node_span_id.value());
      })));
  INTR_RETURN_IF_ERROR(env->AddFunction(
      "tracing-cc-start-node-iteration-span",
      std::function(
          [env, span_mgr](const std::string& tree_id, int64_t node_id,
                          int64_t iteration, const std::string& operation_name,
                          const clips::Symbol& node_type,
                          const std::string& node_name, int64_t parent_span_id,
                          int64_t current_iteration_span_id) -> clips::Value {
            env->mutex()->AssertHeld();
            INTR_ASSIGN_OR_RETURN(
                clips::TraceSpanReferenceId iteration_span_id,
                StartNodeIterationSpan(
                    env, span_mgr, tree_id, static_cast<uint32_t>(node_id),
                    static_cast<int>(iteration), operation_name, node_type,
                    node_name, clips::TraceSpanReferenceId(parent_span_id),
                    clips::TraceSpanReferenceId(current_iteration_span_id)),
                _.LogError().With(Return(clips::Value(
                    clips::TraceSpanManager::kInvalidTraceSpanReferenceId
                        .value()))));

            return clips::Value(iteration_span_id.value());
          })));

  return absl::OkStatus();
}

}  // namespace intrinsic::executive
