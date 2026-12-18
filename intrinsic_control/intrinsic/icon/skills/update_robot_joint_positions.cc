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

#include "intrinsic/icon/skills/update_robot_joint_positions.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "google/protobuf/message.h"
#include "intrinsic/assets/dependencies/cached_channel_factory.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/skills/update_robot_joint_positions.pb.h"
#include "intrinsic/icon/utils/arm_utils.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/proto/skill_service.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/objects/object_world_ids.h"

namespace intrinsic {
namespace skills {
namespace {

struct PartAndHardwareResource {
  std::string part_name;
  std::string hardware_resource_name;
};

std::string FormatAvailablePartNames(
    const icon::IconResolvedDependency& icon_resolved_dependency) {
  std::vector<std::string> part_names;
  part_names.reserve(icon_resolved_dependency.part_configs.size());
  for (const auto& [part_name, unused] :
       icon_resolved_dependency.part_configs) {
    part_names.push_back(part_name);
  }
  std::sort(part_names.begin(), part_names.end());
  return absl::StrCat("[", absl::StrJoin(part_names, ", "), "]");
}

// Returns the (part_name, hardware_resource_name) pairs to update from
// `params`. If `params.part()` is set, resolves that specific part; otherwise
// returns all arm parts on the ICON instance in deterministic order.
absl::StatusOr<std::vector<PartAndHardwareResource>> ResolvePartsToUpdate(
    const intrinsic_proto::skills::UpdateRobotJointPositionsParameters& params,
    const icon::IconResolvedDependency& icon_resolved_dependency) {
  if (!params.part().empty()) {
    const auto it = icon_resolved_dependency.part_configs.find(params.part());
    if (it == icon_resolved_dependency.part_configs.end()) {
      return absl::InvalidArgumentError(absl::StrCat(
          "The ICON instance '", icon_resolved_dependency.server_name,
          "' does not have a part named '", params.part(),
          "'. Available parts are: ",
          FormatAvailablePartNames(icon_resolved_dependency), "."));
    }
    return std::vector<PartAndHardwareResource>{{
        .part_name = params.part(),
        .hardware_resource_name = it->second.hardware_resource_name(),
    }};
  }

  const auto arm_parts_it =
      icon_resolved_dependency.parts.find(icon::kHalArmPartTypeName);
  if (arm_parts_it == icon_resolved_dependency.parts.end() ||
      arm_parts_it->second.empty()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "The ICON instance '", icon_resolved_dependency.server_name,
        "' does not have any arm parts. Specify `part` to select a part. "
        "Available parts are: ",
        FormatAvailablePartNames(icon_resolved_dependency), "."));
  }

  std::vector<PartAndHardwareResource> parts_to_update;
  parts_to_update.reserve(arm_parts_it->second.size());
  for (const auto& [part_name, hardware_resource_name] : arm_parts_it->second) {
    parts_to_update.push_back({
        .part_name = part_name,
        .hardware_resource_name = hardware_resource_name,
    });
  }
  std::sort(parts_to_update.begin(), parts_to_update.end(),
            [](const PartAndHardwareResource& lhs,
               const PartAndHardwareResource& rhs) {
              return lhs.part_name < rhs.part_name;
            });
  return parts_to_update;
}

}  // namespace

std::unique_ptr<SkillInterface> UpdateRobotJointPositions::CreateSkill() {
  return std::make_unique<UpdateRobotJointPositions>();
}

UpdateRobotJointPositions::UpdateRobotJointPositions()
    : UpdateRobotJointPositions(
          assets::dependencies::
              SharedCachedChannelFactoryWithUnlimitedMessageSize()) {}

UpdateRobotJointPositions::UpdateRobotJointPositions(
    absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
        channel_factory)
    : channel_factory_(std::move(channel_factory)) {
  CHECK_NE(channel_factory_, nullptr);
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>>
UpdateRobotJointPositions::Execute(const ExecuteRequest& request,
                                   ExecuteContext& context) {
  INTR_ASSIGN_OR_RETURN(
      auto params,
      request.params<
          intrinsic_proto::skills::UpdateRobotJointPositionsParameters>());

  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_resolved_dependency,
      icon::ConnectToIconResolvedDependency(params.robot(), *channel_factory_));
  LOG(INFO) << "Using ICON instance: " << icon_resolved_dependency.server_name
            << ".";

  INTR_ASSIGN_OR_RETURN(
      const std::vector<PartAndHardwareResource> parts_to_update,
      ResolvePartsToUpdate(params, icon_resolved_dependency));

  world::ObjectWorldClient& world = context.object_world();
  icon::Client icon_client(icon_resolved_dependency.channel);
  for (const auto& [part_name, hardware_resource_name] : parts_to_update) {
    INTR_ASSIGN_OR_RETURN(
        world::KinematicObject kinematic_object,
        world.GetKinematicObject(WorldObjectName(hardware_resource_name)));
    INTR_ASSIGN_OR_RETURN(intrinsic_proto::icon::PartStatus part_status,
                          icon_client.GetSinglePartStatus(part_name));
    const eigenmath::VectorXd joint_values =
        icon::GetSensedJointPosition(part_status);

    eigenmath::VectorXd world_joint_values = kinematic_object.JointPositions();
    if (!world_joint_values.isApprox(joint_values)) {
      LOG(WARNING) << "Joint values for '" << kinematic_object.Name()
                   << "' in world " << world_joint_values
                   << " is different from actual " << joint_values;
    }

    INTR_RETURN_IF_ERROR(
        world.UpdateJointPositions(kinematic_object, joint_values));
  }

  return nullptr;
}

}  // namespace skills
}  // namespace intrinsic
