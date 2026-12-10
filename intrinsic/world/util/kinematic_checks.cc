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

#include "intrinsic/world/util/kinematic_checks.h"

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "intrinsic/motion_planning/path_planning/kinematics_system_proxy_util.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/entity_id.h"
#include "intrinsic/world/world.h"

namespace intrinsic {

absl::Status CheckKinematics(const World& world) {
  for (const RobotCollectionsEntityId robot_id :
       world.GetTypedEntityIds<RobotCollectionsEntityId>()) {
    if (const auto dof_view = world.GetDofKinematicView(robot_id);
        !dof_view.ok() || !*dof_view) {
      return InternalErrorBuilder()
             << "Robot " << world.GetLocalNameForEntityById(robot_id)
             << " has null DofKinematicView";
    }
  }

  for (const RobotCollectionsEntityId robot_id :
       world.GetTypedEntityIds<RobotCollectionsEntityId>()) {
    if (const auto cartesian_view = world.GetCartesianKinematicView(robot_id);
        !cartesian_view.ok() || *cartesian_view == nullptr) {
      LOG(WARNING) << "Robot " << world.GetLocalNameForEntityById(robot_id)
                   << " has no CartesianKinematicView. Skipping..";
      continue;
    }
    INTR_RETURN_IF_ERROR(CreateKinematicsProxy(world, robot_id).status())
        << "CreateKinematicsProxy fails with robot "
        << world.GetLocalNameForEntityById(robot_id);
  }
  return absl::OkStatus();
}

}  // namespace intrinsic
