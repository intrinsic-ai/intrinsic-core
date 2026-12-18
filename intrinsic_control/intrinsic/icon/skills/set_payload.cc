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

#include "intrinsic/icon/skills/set_payload.h"

#include <memory>
#include <string>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "intrinsic/assets/dependencies/cached_channel_factory.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/icon/skills/set_payload.pb.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/cc/skill_utils.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/skills/proto/skill_service.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "intrinsic/world/util/object_reference_utils.h"

namespace intrinsic::skills {
namespace {

using ::intrinsic_proto::skills::SetPayloadParams;

// Returns the robot's kinematic object for `GetFootprint` and `Preview`.
//
// Avoids connecting to ICON if `arm_part` already refers to the robot's object,
// so that footprinting/previewing works even if ICON is not running. Unlike
// `Execute`, this does not verify that `arm_part` is an arm part of `robot`.
absl::StatusOr<world::KinematicObject> GetRobotObjectWithoutExecuting(
    const SetPayloadParams& params, const world::ObjectWorldClient& world,
    const assets::dependencies::ChannelFactory& channel_factory) {
  if (!IsEmptyObjectReference(params.arm_part())) {
    return world.GetKinematicObject(params.arm_part());
  }
  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), channel_factory));
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_resolved_dependency.GetPositionPartAndKinematicObject(world));
  return std::move(part_with_object.kinematic_object);
}

}  // namespace

std::unique_ptr<SkillInterface> SetPayload::CreateSkill() {
  return std::make_unique<SetPayload>();
}

SetPayload::SetPayload()
    : SetPayload(assets::dependencies::
                     SharedCachedChannelFactoryWithUnlimitedMessageSize()) {}

SetPayload::SetPayload(
    absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
        channel_factory)
    : channel_factory_(std::move(channel_factory)) {
  CHECK_NE(channel_factory_, nullptr);
}

absl::StatusOr<intrinsic_proto::skills::Footprint> SetPayload::GetFootprint(
    const GetFootprintRequest& request, GetFootprintContext& context) const {
  INTR_ASSIGN_OR_RETURN(const SetPayloadParams params,
                        request.params<SetPayloadParams>());
  INTR_ASSIGN_OR_RETURN(world::KinematicObject robot,
                        GetRobotObjectWithoutExecuting(
                            params, context.object_world(), *channel_factory_));

  intrinsic_proto::skills::Footprint proto;
  ::intrinsic::skills::AddObjectReservation(
      robot.Name().value(),
      intrinsic_proto::skills::ObjectWorldReservation::WRITE, proto);
  if (!params.robot().name().empty()) {
    ::intrinsic::skills::AddResourceReservation(
        params.robot().name(),
        intrinsic_proto::skills::ResourceReservation::WRITE, proto);
  }
  return proto;
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>> SetPayload::Execute(
    const ExecuteRequest& request, ExecuteContext& context) {
  INTR_ASSIGN_OR_RETURN(const SetPayloadParams params,
                        request.params<SetPayloadParams>());

  INTR_ASSIGN_OR_RETURN(RobotPayload mounted_payload,
                        FromProto(params.mounted_payload()));

  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), *channel_factory_),
      _.LogError());

  world::ObjectWorldClient& world = context.object_world();
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_resolved_dependency.GetPositionPartAndKinematicObject(
          world, params.arm_part()));

  icon::Client icon_client(icon_resolved_dependency.channel);
  absl::Status status = icon_client.SetPayload(
      mounted_payload, part_with_object.part_name, "full_payload");
  if (!status.ok()) {
    if (status.code() == absl::StatusCode::kNotFound) {
      return absl::NotFoundError(absl::StrCat(
          "Cannot set the payload. Does the hardware module provide a "
          "payload_command interface?: ",
          status.message()));
    }
    return status;
  }

  INTR_RETURN_IF_ERROR(world.UpdateMountedPayload(
      part_with_object.kinematic_object, mounted_payload));

  return nullptr;
}

absl::StatusOr<std::unique_ptr<::google::protobuf::Message>>
SetPayload::Preview(const PreviewRequest& request, PreviewContext& context) {
  INTR_ASSIGN_OR_RETURN(const SetPayloadParams params,
                        request.params<SetPayloadParams>());
  world::ObjectWorldClient& world = context.object_world();
  INTR_ASSIGN_OR_RETURN(
      world::KinematicObject robot_object,
      GetRobotObjectWithoutExecuting(params, world, *channel_factory_));
  INTR_ASSIGN_OR_RETURN(RobotPayload mounted_payload,
                        FromProto(params.mounted_payload()));
  INTR_RETURN_IF_ERROR(
      world.UpdateMountedPayload(robot_object, mounted_payload));
  return nullptr;
}

}  // namespace intrinsic::skills
