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

#ifndef INTRINSIC_SIMULATION_GAZEBO_COMPONENTS_DETACHABLE_JOINT_KINEMATIC_COMPONENTS_H_
#define INTRINSIC_SIMULATION_GAZEBO_COMPONENTS_DETACHABLE_JOINT_KINEMATIC_COMPONENTS_H_

#include <string>

#include "gz/sim/Entity.hh"
#include "gz/sim/components/Component.hh"

namespace intrinsic::simulation {

// Opt-out marker placed on a DetachableJoint entity to prevent
// DetachableJointKinematicSystem (and ReconcileDetachableJointKinematics) from
// propagating the parent link's dynamic state to the child subtree across this
// joint.
//
// By default, DetachableJoints follow the parent-carries-child convention:
// attaching a kinematic child subtree to a natively dynamic parent link
// promotes the child subtree to dynamic while the joint is active. Attach this
// component to a DetachableJoint entity when a joint should not trigger
// kinematic inheritance.
using DisableKinematicInheritance =
    ::gz::sim::components::Component<::gz::sim::components::NoData,
                                     class DisableKinematicInheritanceTag>;

// Explicit record stored on a link entity while kinematic inheritance has
// temporarily promoted it from its baseline ("native") kinematic state to
// dynamic because it is attached to a natively dynamic parent.
//
// Keeping this state in the ECM gives a single source of truth shared across
// DetachableJointKinematicSystem, direct ReconcileDetachableJointKinematics()
// calls, and runtime helpers that modify a link's native kinematic state.
struct PromotedKinematicLinkData {
  // The link's kinematic state prior to promotion, restored once no active
  // dynamic-parent attachment path remains.
  bool original_kinematic = true;
  // Provenance of the DetachableJoint that triggered promotion (recorded at
  // promotion time so demotion logs still identify the joint and endpoints
  // after the joint entity is removed from the ECM).
  ::gz::sim::Entity joint = ::gz::sim::kNullEntity;
  std::string parent_link_name;
  std::string child_link_name;

  bool operator==(const PromotedKinematicLinkData&) const = default;
};

using PromotedKinematicLink =
    ::gz::sim::components::Component<PromotedKinematicLinkData,
                                     class PromotedKinematicLinkTag>;

// Internal marker placed on a demoted link whose linear/angular velocity reset
// is deferred until its top-level model is no longer the child of any active
// DetachableJoint.
using PendingKinematicVelocityReset =
    ::gz::sim::components::Component<::gz::sim::components::NoData,
                                     class PendingKinematicVelocityResetTag>;

// World-level marker indicating that the simulation is running in
// PHYSICS_MODE_HYBRID (set by DetachableJointKinematicSystem::Configure(),
// which WorldToSdfConverter only injects in hybrid mode). Systems such as
// torque-command promotion check this marker so links remain kinematic in
// PHYSICS_MODE_KINEMATIC.
using HybridPhysicsMode =
    ::gz::sim::components::Component<::gz::sim::components::NoData,
                                     class HybridPhysicsModeTag>;

}  // namespace intrinsic::simulation

#endif  // INTRINSIC_SIMULATION_GAZEBO_COMPONENTS_DETACHABLE_JOINT_KINEMATIC_COMPONENTS_H_
