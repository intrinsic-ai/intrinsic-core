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

#include "intrinsic/skills/apps/icon2/apply_force_actions.h"

#include <memory>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "google/protobuf/message.h"
#include "intrinsic/assets/dependencies/cached_channel_factory.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/skills/apps/icon2/apply_force_actions.pb.h"
#include "intrinsic/skills/apps/icon2/force_primitive_session.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/objects/transform_node.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"

namespace intrinsic::skills {

using ::intrinsic_proto::force::AllForcePrimitives;
using ::intrinsic_proto::force::State;
using ::intrinsic_proto::force::StateMachine;
using ::intrinsic_proto::skills::ApplyForceActionsParams;

std::unique_ptr<SkillInterface> ApplyForceActions::CreateSkill() {
  return std::make_unique<ApplyForceActions>();
}

ApplyForceActions::ApplyForceActions()
    : ApplyForceActions(
          assets::dependencies::
              SharedCachedChannelFactoryWithUnlimitedMessageSize()) {}

ApplyForceActions::ApplyForceActions(
    absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
        channel_factory)
    : channel_factory_(std::move(channel_factory)) {
  CHECK_NE(channel_factory_, nullptr);
}

absl::StatusOr<intrinsic_proto::skills::Footprint>
ApplyForceActions::GetFootprint(const GetFootprintRequest& request,
                                GetFootprintContext& context) const {
  INTR_ASSIGN_OR_RETURN(ApplyForceActionsParams params,
                        request.params<ApplyForceActionsParams>());
  return GetForceSkillFootprint(context, params.robot(), *channel_factory_,
                                params.arm_part());
}

// Dereferences the transform nodes to poses relative to the task frame.
//
// Returns an error if the reference frame is not set.
absl::Status DereferenceTransformNodes(const world::ObjectWorldClient& world,
                                       const world::TransformNode& task_frame,
                                       StateMachine& state_machine) {
  for (State& state : *state_machine.mutable_states()) {
    AllForcePrimitives& force_primitive = *state.mutable_force_primitive();
    if (force_primitive.has_align_rotation_with_frame()) {
      intrinsic_proto::force::AlignRotationWithFrame& align_with_frame =
          *force_primitive.mutable_align_rotation_with_frame();
      if (align_with_frame.reference_frame().has_reference()) {
        INTR_ASSIGN_OR_RETURN(
            world::TransformNode reference_frame,
            world.GetTransformNode(
                align_with_frame.reference_frame().reference()));
        INTR_ASSIGN_OR_RETURN(Pose task_t_reference,
                              world.GetTransform(task_frame, reference_frame));
        *align_with_frame.mutable_reference_frame()
             ->mutable_task_frame_t_reference_frame() =
            ToProto(task_t_reference);
      }
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>>
ApplyForceActions::Execute(const ExecuteRequest& request,
                           ExecuteContext& context) {
  INTR_ASSIGN_OR_RETURN(ApplyForceActionsParams params,
                        request.params<ApplyForceActionsParams>());

  if (!params.has_tool()) {
    return absl::InvalidArgumentError("No tool frame set in the parameters.");
  }
  // Set the task frame.
  const intrinsic_proto::world::TransformNodeReference task_frame_reference =
      params.has_task_frame() ? params.task_frame() : params.tool();
  world::ObjectWorldClient& world = context.object_world();
  INTR_ASSIGN_OR_RETURN(const world::TransformNode task_frame,
                        world.GetTransformNode(task_frame_reference));
  INTR_RETURN_IF_ERROR(
      DereferenceTransformNodes(world, task_frame, *params.mutable_actions()));

  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), *channel_factory_));
  INTR_ASSIGN_OR_RETURN(
      ForceRobotParts robot_parts,
      ResolveForceRobotParts(icon_resolved_dependency, world, params.arm_part(),
                             params.force_torque_sensor_part()));

  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<ForcePrimitiveSession> force_session,
      ForcePrimitiveSession::Create(
          context, robot_parts, params.environment_stiffness(), params.tool(),
          task_frame_reference, params.configuration()));

  INTR_RETURN_IF_ERROR(force_session->Start(params.actions()));
  INTR_RETURN_IF_ERROR(force_session->WaitDone());
  INTR_RETURN_IF_ERROR(force_session->End());

  return nullptr;
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>>
ApplyForceActions::Preview(const PreviewRequest& request,
                           PreviewContext& context) {
  // A useful preview is not possible for user defined sensor based control.
  return nullptr;
}

}  // namespace intrinsic::skills
