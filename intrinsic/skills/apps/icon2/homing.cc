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

#include "intrinsic/skills/apps/icon2/homing.h"

#include <memory>
#include <string>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/cleanup/cleanup.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/clock.h"
#include "intrinsic/assets/dependencies/cached_channel_factory.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/homing_info.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/cc_client/client_utils.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/common/id_types.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/icon/utils/arm_utils.h"
#include "intrinsic/skills/apps/icon2/homing.pb.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/cc/skill_utils.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/skills/proto/skill_service.pb.h"
#include "intrinsic/util/grpc/channel_interface.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/util/object_reference_utils.h"

namespace intrinsic::skills {

using ::intrinsic_proto::skills::HomingParams;

std::unique_ptr<SkillInterface> Homing::CreateSkill() {
  return std::make_unique<Homing>();
}

Homing::Homing()
    : Homing(assets::dependencies::
                 SharedCachedChannelFactoryWithUnlimitedMessageSize()) {}

Homing::Homing(
    absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
        channel_factory)
    : channel_factory_(std::move(channel_factory)) {
  CHECK_NE(channel_factory_, nullptr);
}

absl::StatusOr<intrinsic_proto::skills::Footprint> Homing::GetFootprint(
    const GetFootprintRequest& request, GetFootprintContext& context) const {
  INTR_ASSIGN_OR_RETURN(
      const intrinsic_proto::skills::HomingParams params,
      request.params<intrinsic_proto::skills::HomingParams>());

  world::ObjectWorldClient& world = context.object_world();
  if (!IsEmptyObjectReference(params.icon_part())) {
    // Avoid connecting to ICON if `icon_part` already refers to the robot's
    // object, so that footprinting works even if ICON is not running. Unlike
    // `Execute`, this does not verify that `icon_part` is an arm part of
    // `robot`.
    INTR_ASSIGN_OR_RETURN(const world::KinematicObject robot,
                          world.GetKinematicObject(params.icon_part()));
    return ::intrinsic::skills::CreateObjectReservationFootprint(
        robot.Name().value(),
        intrinsic_proto::skills::ObjectWorldReservation::WRITE);
  }

  // Without `icon_part`, use the single arm part of the ICON instance. In
  // `Execute`, it is checked that there is only one arm part in this case.
  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), *channel_factory_));
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_resolved_dependency.GetPositionPartAndKinematicObject(world));
  return ::intrinsic::skills::CreateObjectReservationFootprint(
      part_with_object.kinematic_object.Name().value(),
      intrinsic_proto::skills::ObjectWorldReservation::WRITE);
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>> Homing::Execute(
    const ExecuteRequest& request, ExecuteContext& context) {
  INTR_ASSIGN_OR_RETURN(const HomingParams params,
                        request.params<HomingParams>());
  world::ObjectWorldClient& world = context.object_world();

  std::string drive_name = params.drive_name();
  if (drive_name.empty()) {
    return absl::InvalidArgumentError(
        "Parameter `drive_name` must not be empty.");
  }

  if (!params.has_timeout()) {
    return absl::InvalidArgumentError("Parameter `timeout` must be set.");
  }
  INTR_ASSIGN_OR_RETURN(const absl::Duration timeout,
                        ToAbslDuration(params.timeout()));
  if (timeout > absl::Seconds(180)) {
    return absl::InvalidArgumentError(
        "Parameter `timeout` must be less than the skill execution timeout of "
        "3 minutes.");
  }
  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), *channel_factory_));
  std::shared_ptr<ChannelInterface> icon_channel =
      icon_resolved_dependency.channel;
  icon::Client icon_client(icon_channel);

  // If `icon_part` is not set, the single arm part of the ICON instance is
  // used. Otherwise, `icon_part` must correspond to an arm part of `robot`.
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_resolved_dependency.GetPositionPartAndKinematicObject(
          world, params.icon_part()));
  const std::string icon_part_name = part_with_object.part_name;
  world::KinematicObject kinematic_object =
      std::move(part_with_object.kinematic_object);

  // This Cleanup will ensure the joint position of the robot is updated in the
  // world no matter how we exit.
  absl::Cleanup update_robot_on_exit = [icon_part_name, &icon_client,
                                        &kinematic_object, &world]() {
    auto part_status_or = icon_client.GetSinglePartStatus(icon_part_name);
    if (!part_status_or.ok()) {
      LOG(WARNING) << "Failed to get part status upon finishing Execute.";
      return;
    }
    eigenmath::VectorXd dof_values =
        icon::GetSensedJointPosition(*part_status_or);
    auto status = world.UpdateJointPositions(kinematic_object, dof_values);
    if (!status.ok()) {
      LOG(WARNING) << "Failed to update world with robot position upon "
                      "finishing Execute.";
    }
  };

  // Create an ICON session with an instance of the homing action.
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<icon::Session> session,
      icon::Session::Start(icon_channel, {std::string(icon_part_name)},
                           context.logging_context().data_logger_context));

  icon::HomingInfo::FixedParams homing_params;
  homing_params.set_drive_name(drive_name);
  if (params.has_homing_method()) {
    homing_params.set_homing_method(params.homing_method());
  }
  if (params.has_offset()) {
    homing_params.set_offset(params.offset());
  }
  if (params.has_search_speed()) {
    homing_params.set_search_speed(params.search_speed());
  }
  if (params.has_creep_speed()) {
    homing_params.set_creep_speed(params.creep_speed());
  }
  if (params.has_acceleration()) {
    homing_params.set_acceleration(params.acceleration());
  }
  if (params.has_ignore_is_settled_condition()) {
    homing_params.set_ignore_is_settled_condition(
        params.ignore_is_settled_condition());
  }

  // Actually set up the action.
  icon::ReactionHandle homing_attained(1);
  icon::ActionDescriptor homing_descriptor =
      icon::ActionDescriptor(icon::HomingInfo::kActionTypeName,
                             icon::ActionInstanceId(1), icon_part_name)
          .WithFixedParams(homing_params)
          .WithReaction(icon::ReactionDescriptor(icon::IsDone())
                            .WithHandle(homing_attained));

  INTR_ASSIGN_OR_RETURN(icon::Action action,
                        session->AddAction(homing_descriptor), _.LogError());
  INTR_RETURN_IF_ERROR(session->StartAction(action)) << "While starting Action";

  // Wait until the action is done.
  const absl::Time deadline = absl::Now() + timeout;

  if (absl::Status status =
          session->RunWatcherLoopUntilReaction(homing_attained, deadline);
      !status.ok()) {
    LOG(ERROR) << "Failed to run watcher loop: " << status;
    return status;
  }
  if (absl::Status status = session->End(); !status.ok()) {
    LOG(ERROR) << "Failed to end session: " << status;
    return status;
  }
  LOG(INFO) << "Homing completed successfully.";
  return nullptr;
}

absl::StatusOr<std::unique_ptr<::google::protobuf::Message>> Homing::Preview(
    const PreviewRequest& request, PreviewContext& context) {
  // NO-OP, assume that the current homing position is valid.
  return nullptr;
}

}  // namespace intrinsic::skills
