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

#include <memory>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/cartesian_kinematic_view.h"
#include "intrinsic/world/collision/collision_checker.h"
#include "intrinsic/world/collision/util/collision_world_util.h"
#include "intrinsic/world/dof_kinematic_view.h"
#include "intrinsic/world/entity_id.h"
#include "intrinsic/world/world.h"

namespace intrinsic {
namespace {

absl::Status CheckRobotKinematics(const World& world,
                                  const RobotCollectionsEntityId robot_id) {
  INTR_ASSIGN_OR_RETURN(const bool is_kinematic_chain,
                        world.IsChainKinematicChain(robot_id));
  World world_copy = world.Clone();
  std::unique_ptr<DofKinematicView> dof_view;
  if (is_kinematic_chain) {
    INTR_ASSIGN_OR_RETURN(const LinkEntityId base_link_id,
                          world_copy.GetBaseLink(robot_id));
    INTR_ASSIGN_OR_RETURN(
        const AttachmentEntityId tip_id,
        world_copy.GetFinalEntityOfRobotKinematicChain(robot_id));
    // Validates movable joints exist along the base-to-tip chain for collision
    // checking.
    INTR_ASSIGN_OR_RETURN(dof_view,
                          world_copy.GetDofKinematicView(base_link_id, tip_id));
    // Validates full chain topology and FK/IK initialization between base and
    // tip.
    INTR_ASSIGN_OR_RETURN(
        const std::unique_ptr<CartesianKinematicView> cart_view,
        world_copy.GetCartesianKinematicView(base_link_id, tip_id));
    INTR_RET_CHECK(cart_view != nullptr);
  } else {
    INTR_ASSIGN_OR_RETURN(dof_view, world_copy.GetDofKinematicView(robot_id));
  }
  INTR_ASSIGN_OR_RETURN(
      const std::shared_ptr<CollisionChecker> collision_checker,
      GetCollisionCheckerForDofView(&world_copy, *dof_view));
  INTR_RET_CHECK(collision_checker != nullptr);
  return absl::OkStatus();
}

}  // namespace

absl::Status CheckKinematics(const World& world) {
  // Verifies every robot's joint collection resolves to a valid DoF view.
  for (const RobotCollectionsEntityId robot_id :
       world.GetTypedEntityIds<RobotCollectionsEntityId>()) {
    if (const auto dof_view = world.GetDofKinematicView(robot_id);
        !dof_view.ok() || !*dof_view) {
      return InternalErrorBuilder()
             << "Robot " << world.GetLocalNameForEntityById(robot_id)
             << " has null DofKinematicView";
    }
  }

  // Skips robots without a solvable frame before chain and collision checks.
  for (const RobotCollectionsEntityId robot_id :
       world.GetTypedEntityIds<RobotCollectionsEntityId>()) {
    if (const auto cartesian_view = world.GetCartesianKinematicView(robot_id);
        !cartesian_view.ok() || *cartesian_view == nullptr) {
      LOG(WARNING) << "Robot " << world.GetLocalNameForEntityById(robot_id)
                   << " has no CartesianKinematicView. Skipping..";
      continue;
    }
    INTR_RETURN_IF_ERROR(CheckRobotKinematics(world, robot_id))
        << "Kinematic check failed for robot "
        << world.GetLocalNameForEntityById(robot_id);
  }
  return absl::OkStatus();
}

}  // namespace intrinsic
