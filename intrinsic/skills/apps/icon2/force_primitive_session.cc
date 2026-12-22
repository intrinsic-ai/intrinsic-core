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

#include "intrinsic/skills/apps/icon2/force_primitive_session.h"

#include <memory>
#include <string>
#include <utility>

#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_primitive_info.h"
#include "intrinsic/icon/cc_client/client_utils.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/cc_client/state_variable_path.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/icon/control/primitives/force_control/state_machine_builder.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/skills/cc/execute_context.h"
#include "intrinsic/skills/cc/get_footprint_context.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/cc/skill_utils.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_specs.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/objects/transform_node.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"
#include "intrinsic/world/util/object_reference_utils.h"

namespace intrinsic::skills {

namespace {

// The default confidence threshold in [0, 1] to classify motion as unstable.
// With instability detection enabled, a transition to error will be triggered
// when the instability confidence exceeds this threshold.
constexpr double kDefaultInstabilityDetectionConfidenceThreshold = 0.7;

// Returns the instability detection confidence threshold from
// `force_skill_params` or the default value, and validates that it is in the
// range [0, 1].
absl::StatusOr<double> GetInstabilityDetectionConfidenceThreshold(
    const intrinsic_proto::manipulation::skills::ForceSkillParams& params) {
  const double confidence_threshold =
      params.has_instability_detection_confidence_threshold()
          ? params.instability_detection_confidence_threshold()
          : kDefaultInstabilityDetectionConfidenceThreshold;
  if (confidence_threshold < 0.0 || confidence_threshold > 1.0) {
    return absl::InvalidArgumentError(
        absl::StrCat("The instability detection confidence threshold must be "
                     "in [0, 1]. Got ",
                     confidence_threshold, "."));
  }
  return confidence_threshold;
}

// Creates an execution error for instability detection.
absl::StatusOr<icon::force_primitive::ExecutionError>
InstabilityExecutionError() {
  icon::force_primitive::ExecutionError execution_error(
      /*state_name*/ "",  // Instability could be detected in any state.
      /*error_message=*/"Instability detected while running force control");

  execution_error.SetInstabilityDetectedErrorCode();

  return execution_error;
}

// Builds a wrench instability reaction descriptor for the
// `force_torque_sensor_part_name` part. The reaction descriptor contains a
// transition to the final stop action and the enqueuing of an error with
// specific error code to the `error_queue`.
absl::StatusOr<icon::ReactionDescriptor> CreateWrenchInstabilityReaction(
    icon::ActionInstanceId final_stop_action_id,
    absl::string_view force_torque_sensor_part_name,
    const double instability_detection_confidence_threshold,
    icon::force_primitive::ErrorQueue* error_queue) {
  const icon::Condition instability_condition =
      icon::IsGreaterThan(icon::FTWrenchStabilityIndexStateVariablePath(
                              force_torque_sensor_part_name),
                          instability_detection_confidence_threshold);

  INTR_ASSIGN_OR_RETURN(
      const icon::force_primitive::ExecutionError instability_execution_error,
      InstabilityExecutionError());

  return icon::ReactionDescriptor(instability_condition)
      .WithRealtimeActionOnCondition(final_stop_action_id)
      .WithWatcherOnCondition(
          [error_queue,
           execution_error = std::move(instability_execution_error)]() {
            LOG(ERROR) << "Instability detected, stopping execution";

            if (absl::Status status = error_queue->Enqueue(execution_error);
                !status.ok()) {
              // Can only fail if the queue is closed or full which should
              // not happen. In that case the skill would still finish early
              // but succeed.
              LOG(ERROR) << "Failed to enqueue error: " << status
                         << "; running state failed with error: "
                         << execution_error.error_message();
            }
          });
}

absl::StatusOr<intrinsic_proto::icon::actions::proto::TaskParams>
BuildTaskParams(
    const world::ObjectWorldClient& world,
    const world::KinematicObject& robot_object,
    const intrinsic_proto::manipulation::skills::ContactStiffnessParams&
        environment_stiffness,
    const intrinsic_proto::world::TransformNodeReference& tool_reference,
    const intrinsic_proto::world::TransformNodeReference&
        task_frame_reference) {
  intrinsic_proto::icon::actions::proto::TaskParams task_params;
  *task_params.mutable_environment_stiffness() = environment_stiffness;

  INTR_ASSIGN_OR_RETURN(world::TransformNode tool,
                        world.GetTransformNode(tool_reference),
                        _.SetPrepend() << "No tool frame found: ");

  // Set the task frame.
  INTR_ASSIGN_OR_RETURN(const world::TransformNode task_frame,
                        world.GetTransformNode(task_frame_reference),
                        _.SetPrepend() << "No task frame found: ");
  INTR_ASSIGN_OR_RETURN(const Pose3d base_t_task,
                        world.GetTransform(robot_object, task_frame));
  *task_params.mutable_robot_base_t_task() = ToProto(base_t_task);

  // Set the robot tool frame.
  INTR_ASSIGN_OR_RETURN(world::TransformNode flange,
                        robot_object.GetSingleIsoFlangeFrame());
  INTR_ASSIGN_OR_RETURN(Pose flange_t_tool, world.GetTransform(flange, tool));
  *task_params.mutable_robot_tip_t_robot_tool() = ToProto(flange_t_tool);

  // Set the joint and Cartesian limits.
  *task_params.mutable_joint_limits() =
      ToProto(robot_object.JointApplicationLimits());

  INTR_ASSIGN_OR_RETURN(CartesianLimits cartesian_limits,
                        robot_object.GetCartesianLimits());
  *task_params.mutable_cartesian_limits() = icon::ToProto(cartesian_limits);

  return task_params;
}

}  // namespace

ForcePrimitiveSession::ForcePrimitiveSession(
    ExecuteContext& context, std::shared_ptr<ChannelInterface> icon_channel,
    absl::string_view position_part_name,
    absl::string_view force_torque_sensor_part_name,
    const intrinsic_proto::icon::actions::proto::TaskParams& task_params,
    const intrinsic_proto::icon::ForceControlSettings& force_control_settings,
    const intrinsic_proto::manipulation::skills::ForceSkillParams&
        force_skill_params)
    : context_(context),
      icon_channel_(std::move(icon_channel)),
      position_part_name_(position_part_name),
      force_torque_sensor_part_name_(force_torque_sensor_part_name),
      task_params_(task_params),
      force_control_settings_(force_control_settings),
      force_skill_params_(force_skill_params) {
  cancellation_thread_ = Thread([this]() {
    if (!context_.canceller().Wait(absl::InfiniteDuration())) {
      return;
    }
    LOG(INFO) << "Cancelling Execution.";
    const icon::Action& stop_action =
        action_name_to_action_.at(icon::force_primitive::kFinalStopActionName);
    if (auto status = session_->StartAction(stop_action); !status.ok()) {
      LOG(ERROR) << "Failed to start stop action: " << status;
    }
  });
}

ForcePrimitiveSession::~ForcePrimitiveSession() {
  if (session_) {
    if (absl::Status status = End(); !status.ok()) {
      LOG(ERROR) << "ForcePrimitiveSession::End() failed:" << status;
    }
  }
  context_.canceller().StopWait();
}

absl::Status ForcePrimitiveSession::End() {
  INTR_RETURN_IF_ERROR(session_->End());
  error_queue_->Close();
  session_.reset();
  return CheckErrorQueue();
}

absl::Status ForcePrimitiveSession::Stop() {
  if (!session_) {
    return absl::FailedPreconditionError("No session running.");
  }
  INTR_ASSIGN_OR_RETURN(icon::Action stop_action,
                        GetAction(icon::force_primitive::kFinalStopActionName));

  return session_->StartAction(stop_action);
}

absl::Status ForcePrimitiveSession::WaitDone() {
  INTR_RETURN_IF_ERROR(
      session_->RunWatcherLoopUntilReaction(final_state_done_));
  if (context_.canceller().cancelled()) {
    return absl::CancelledError("Execution was cancelled.");
  }

  return CheckErrorQueue();
}

absl::StatusOr<ForceRobotParts> ResolveForceRobotParts(
    const icon::IconResolvedDependency& icon_resolved_dependency,
    const world::ObjectWorldClient& world,
    const intrinsic_proto::world::ObjectReference& arm_part,
    absl::string_view force_torque_sensor_part_name) {
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_resolved_dependency.GetPositionPartAndKinematicObject(world,
                                                                 arm_part));

  std::string ft_part_name(force_torque_sensor_part_name);
  if (ft_part_name.empty()) {
    INTR_ASSIGN_OR_RETURN(
        ft_part_name, icon_resolved_dependency.GetForceTorqueSensorPartName());
  }

  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::icon::ForceControlSettings force_control_settings,
      icon_resolved_dependency.GetForceControlSettings(ft_part_name));

  return ForceRobotParts{
      .icon_channel = icon_resolved_dependency.channel,
      .robot_object = std::move(part_with_object.kinematic_object),
      .position_part_name = std::move(part_with_object.part_name),
      .force_torque_sensor_part_name = std::move(ft_part_name),
      .force_control_settings = std::move(force_control_settings),
  };
}

absl::StatusOr<std::unique_ptr<ForcePrimitiveSession>>
ForcePrimitiveSession::Create(
    ExecuteContext& context, const ForceRobotParts& robot_parts,
    const intrinsic_proto::manipulation::skills::ContactStiffnessParams&
        environment_stiffness,
    const intrinsic_proto::world::TransformNodeReference& tool_reference,
    const intrinsic_proto::world::TransformNodeReference& task_frame_reference,
    const intrinsic_proto::manipulation::skills::ForceSkillParams&
        force_skill_params) {
  if (robot_parts.icon_channel == nullptr) {
    return absl::InvalidArgumentError("icon_channel must not be null.");
  }
  if (robot_parts.position_part_name.empty()) {
    return absl::InvalidArgumentError("position_part_name must not be empty.");
  }
  if (robot_parts.force_torque_sensor_part_name.empty()) {
    return absl::InvalidArgumentError(
        "force_torque_sensor_part_name must not be empty.");
  }

  INTR_ASSIGN_OR_RETURN(
      const intrinsic_proto::icon::actions::proto::TaskParams task_params,
      BuildTaskParams(context.object_world(), robot_parts.robot_object,
                      environment_stiffness, tool_reference,
                      task_frame_reference));

  return absl::WrapUnique(new ForcePrimitiveSession(
      context, robot_parts.icon_channel, robot_parts.position_part_name,
      robot_parts.force_torque_sensor_part_name, task_params,
      robot_parts.force_control_settings, force_skill_params));
}

absl::Status ForcePrimitiveSession::Start(
    const intrinsic_proto::force::StateMachine& state_machine,
    absl::flat_hash_map<std::string, std::function<void()>> callbacks) {
  absl::flat_hash_set<std::string> transition_names;
  for (const auto& state : state_machine.states()) {
    for (const auto& transition : state.transitions()) {
      if (!transition.name().empty()) {
        if (!transition_names.insert(transition.name()).second) {
          return absl::InvalidArgumentError(
              absl::StrCat("Duplicate transition name: ", transition.name()));
        }
      }
    }
  }

  icon::ReactionHandle final_state_done;

  INTR_ASSIGN_OR_RETURN(
      icon::force_primitive::StateMachineBuilderResult result,
      icon::force_primitive::BuildStateMachine(
          state_machine,
          {.position_part_name = position_part_name_,
           .force_torque_sensor_part_name = force_torque_sensor_part_name_,
           .task_params = task_params_,
           .force_control_settings = force_control_settings_},
          final_state_done, callbacks));
  if (result.error_queue == nullptr) {
    return absl::InternalError(
        "State machine builder returned a null error queue.");
  }

  final_state_done_ = std::move(final_state_done);
  error_queue_ = std::move(result.error_queue);

  if (force_skill_params_.enable_instability_detection()) {
    // An instability reaction is attached to each user action descriptor
    // (excluding tare and final stop). A transition to error is triggered if
    // the value of the stability index computed in the F/T sensor part rises
    // above the critical confidence threshold.
    INTR_ASSIGN_OR_RETURN(
        const double instability_detection_confidence_threshold,
        GetInstabilityDetectionConfidenceThreshold(force_skill_params_));
    INTR_ASSIGN_OR_RETURN(
        const icon::ActionInstanceId final_stop_action_id,
        result.GetActionId(icon::force_primitive::kFinalStopActionName));
    INTR_ASSIGN_OR_RETURN(
        const icon::ActionInstanceId tare_action_id,
        result.GetActionId(icon::force_primitive::kTareActionName));

    INTR_ASSIGN_OR_RETURN(
        const icon::ReactionDescriptor instability_reaction_descriptor,
        CreateWrenchInstabilityReaction(
            final_stop_action_id, force_torque_sensor_part_name_,
            instability_detection_confidence_threshold, error_queue_.get()));

    for (auto& action_descriptor : result.action_descriptors) {
      if (action_descriptor.Id() != tare_action_id &&
          action_descriptor.Id() != final_stop_action_id) {
        action_descriptor.WithReaction(instability_reaction_descriptor);
      }
    }
  }

  INTR_ASSIGN_OR_RETURN(
      session_,
      icon::Session::Start(
          icon_channel_, {position_part_name_, force_torque_sensor_part_name_},
          context_.logging_context().data_logger_context));

  INTR_ASSIGN_OR_RETURN(const std::vector<icon::Action> actions,
                        session_->AddActions(result.action_descriptors));
  for (const auto& [name, id] : result.name_to_id) {
    action_name_to_action_.insert({name, std::move(actions.at(id.value()))});
  }

  INTR_ASSIGN_OR_RETURN(icon::Action tare_action,
                        GetAction(icon::force_primitive::kTareActionName));

  INTR_RETURN_IF_ERROR(session_->StartAction(tare_action));

  context_.canceller().Ready();
  return absl::OkStatus();
}

absl::Status ForcePrimitiveSession::CheckErrorQueue() {
  if (!error_queue_->IsEmpty()) {
    std::stringstream error_message;
    error_message
        << "State machine execution failed with the following errors: ";
    std::optional<icon::force_primitive::ExecutionError> first_error_with_code;
    ExtendedStatusOptions options;
    while (!error_queue_->IsEmpty()) {
      INTR_ASSIGN_OR_RETURN(icon::force_primitive::ExecutionError error,
                            error_queue_->Dequeue(absl::ZeroDuration()));

      error_message << "State " << error.state_name()
                    << " failed with error: " << error.error_message() << "; ";

      // Return an extended status with the first error code and add all
      // subsequent errors with error codes to the context.
      if (error.error_code().has_value()) {
        if (!first_error_with_code.has_value()) {
          first_error_with_code = error;
        }
        options.context.push_back(
            CreateExtendedStatus(*error.error_code(), error.error_message()));
      }
    }
    if (first_error_with_code.has_value()) {
      return CreateStatus(*first_error_with_code->error_code(),
                          error_message.str(), absl::StatusCode::kAborted,
                          options);
    } else {
      return absl::AbortedError(error_message.str());
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<intrinsic_proto::skills::Footprint> GetForceSkillFootprint(
    GetFootprintContext& context,
    const intrinsic_proto::assets::v1::ResolvedDependency& robot,
    const intrinsic_proto::world::ObjectReference& arm_part) {
  return GetForceSkillFootprint(context, robot,
                                *icon::DefaultIconChannelFactory(), arm_part);
}

absl::StatusOr<intrinsic_proto::skills::Footprint> GetForceSkillFootprint(
    GetFootprintContext& context,
    const intrinsic_proto::assets::v1::ResolvedDependency& robot,
    const assets::dependencies::ChannelFactory& channel_factory,
    const intrinsic_proto::world::ObjectReference& arm_part) {
  std::string robot_name;
  if (!IsEmptyObjectReference(arm_part)) {
    // Avoid connecting to ICON if `arm_part` already refers to the robot's
    // object, so that footprinting works even if ICON is not running. Unlike
    // `Execute`, this does not verify that `arm_part` is an arm part of
    // `robot`.
    INTR_ASSIGN_OR_RETURN(world::KinematicObject robot_object,
                          context.object_world().GetKinematicObject(arm_part));
    robot_name = robot_object.Name().value();
  } else {
    INTR_ASSIGN_OR_RETURN(
        icon::IconResolvedDependency icon_resolved_dependency,
        icon::ConnectToIconResolvedDependency(robot, channel_factory));
    INTR_ASSIGN_OR_RETURN(
        icon::PositionPartWithObject part_with_object,
        icon_resolved_dependency.GetPositionPartAndKinematicObject(
            context.object_world()));
    robot_name = part_with_object.kinematic_object.Name().value();
  }

  intrinsic_proto::skills::Footprint proto;
  ::intrinsic::skills::AddObjectReservation(
      robot_name, intrinsic_proto::skills::ObjectWorldReservation::WRITE,
      proto);
  ::intrinsic::skills::AddResourceReservation(
      robot_name, intrinsic_proto::skills::ResourceReservation::WRITE, proto);
  return proto;
}

absl::StatusOr<icon::Action> ForcePrimitiveSession::GetAction(
    absl::string_view action_name) {
  auto it = action_name_to_action_.find(action_name);
  if (it == action_name_to_action_.end()) {
    return absl::NotFoundError(
        absl::StrCat("Action '", action_name, "' not found."));
  }
  return it->second;
}

absl::StatusOr<std::unique_ptr<
    icon::StreamWriterInterface<icon::ForcePrimitiveInfo::StreamingParams>>>
ForcePrimitiveSession::StreamWriter(absl::string_view action_name) {
  INTR_ASSIGN_OR_RETURN(const icon::Action action, GetAction(action_name));
  return session_->StreamWriter<icon::ForcePrimitiveInfo::StreamingParams>(
      action, icon::ForcePrimitiveInfo::kStreamingInputName);
}

}  // namespace intrinsic::skills
