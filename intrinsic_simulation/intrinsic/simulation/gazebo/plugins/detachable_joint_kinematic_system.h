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

#ifndef INTRINSIC_SIMULATION_GAZEBO_PLUGINS_DETACHABLE_JOINT_KINEMATIC_SYSTEM_H_
#define INTRINSIC_SIMULATION_GAZEBO_PLUGINS_DETACHABLE_JOINT_KINEMATIC_SYSTEM_H_

#include <memory>
#include <vector>

#include "gz/sim/Entity.hh"
#include "gz/sim/EntityComponentManager.hh"
#include "gz/sim/EventManager.hh"
#include "gz/sim/System.hh"
#include "gz/sim/Types.hh"
#include "sdf/Element.hh"

namespace intrinsic::simulation {

// Summary of state transitions performed by a single call to
// ReconcileDetachableJointKinematics().
struct KinematicReconcileResult {
  // Links newly promoted from kinematic to dynamic during this call.
  std::vector<::gz::sim::Entity> promoted_links;
  // Links restored to their original kinematic state during this call.
  std::vector<::gz::sim::Entity> restored_links;
  // Restored kinematic links whose linear/angular velocities were zeroed during
  // this call.
  std::vector<::gz::sim::Entity> zeroed_links;
  // True if any relevant link did not yet have a Kinematic component (e.g. a
  // newly spawned link before Physics::Update has initialized it), indicating
  // reconciliation should run again on the next step.
  bool has_uninitialized_links = false;
};

// Reconciles link kinematic state across all active runtime DetachableJoints in
// `ecm` so that kinematic links inherit dynamic simulation when attached to a
// natively dynamic parent (e.g. in PHYSICS_MODE_HYBRID, detachable fingers or
// swappable grippers mounted onto dynamic robot links and workpieces grasped by
// those grippers).
//
// Convention & opt-out:
// - DetachableJoints follow a parent-carries-child convention by default:
//   attaching a child link to a natively dynamic parent link promotes the
//   child's attached subtree to dynamic while the joint is active.
// - To opt a specific DetachableJoint out of kinematic inheritance (e.g. an
//   auxiliary constraint where the parent does not carry the child), attach the
//   `DisableKinematicInheritance` component to the joint entity.
//
// Promotion & restoration rules (mirroring `EntitiesBelowForceTorqueSensors` in
// `world_to_sdf.cc`):
// - Starting from every active, non-opted-out DetachableJoint whose parent link
//   is natively dynamic (not static, not world-fixed, and not itself only
//   promoted by another DetachableJoint), traverse the child's entire attached
//   subtree across all structural joints (fixed, prismatic, revolute, etc.),
//   non-grounded model/nested-model containment, and chained DetachableJoints.
// - Static links and world-fixed links are never promoted and terminate
//   traversal; links attached to kinematic, static, or world-fixed parents are
//   not promoted; natively dynamic links are never modified.
// - Each promoted link's prior kinematic state is recorded explicitly in the
//   ECM via `PromotedKinematicLink` so DetachableJointKinematicSystem, direct
//   calls to this function, and `SetLinkNativeKinematic()` share a single
//   source of truth.
// - Once no active dynamic-parent attachment path remains, each promoted link
//   is restored to its saved `original_kinematic` state (`SetKinematic`) and,
//   when restored to kinematic, its linear/angular velocities and enabled ECM
//   velocity components are reset to zero so Bullet-Featherstone does not carry
//   residual dynamic velocity into kinematic motion.
//
// This function is stateless (all durable tracking lives in ECM components) and
// may be invoked directly in unit tests without a Gazebo Server or by callers
// that need kinematic commands populated within the same simulation step.
KinematicReconcileResult ReconcileDetachableJointKinematics(
    ::gz::sim::EntityComponentManager& ecm);

// Updates a link's baseline ("native") kinematic state while coordinating with
// active DetachableJoint kinematic inheritance:
// - If `link` is currently promoted via `PromotedKinematicLink`:
//   - `kinematic == false`: adopts the link as natively dynamic (removes
//     `PromotedKinematicLink` so it stays dynamic after detach).
//   - `kinematic == true`: keeps `original_kinematic = true` so the link stays
//     dynamic while attached and reverts to kinematic on detach.
// - Otherwise, applies `gz::sim::Link(link).SetKinematic(ecm, kinematic)`
//   directly.
void SetLinkNativeKinematic(::gz::sim::Entity link, bool kinematic,
                            ::gz::sim::EntityComponentManager& ecm);

// Gazebo world System wrapper around ReconcileDetachableJointKinematics().
//
// Automatically injected by `WorldToSdfConverter` in `PHYSICS_MODE_HYBRID` and
// scheduled at `kDetachableJointKinematicSystemPriority` (after default-
// priority systems in PreUpdate, before Physics::Update) so DetachableJoints
// created during a tick are promoted in the same physics step.
class DetachableJointKinematicSystem final
    : public ::gz::sim::System,
      public ::gz::sim::ISystemConfigure,
      public ::gz::sim::ISystemConfigurePriority,
      public ::gz::sim::ISystemPreUpdate {
 public:
  void Configure(const ::gz::sim::Entity& entity,
                 const std::shared_ptr<const ::sdf::Element>& sdf,
                 ::gz::sim::EntityComponentManager& ecm,
                 ::gz::sim::EventManager& event_manager) override;

  ::gz::sim::System::PriorityType ConfigurePriority() override;

  void PreUpdate(const ::gz::sim::UpdateInfo& info,
                 ::gz::sim::EntityComponentManager& ecm) override;

 private:
  struct JointEdge {
    ::gz::sim::Entity joint = ::gz::sim::kNullEntity;
    ::gz::sim::Entity parent_link = ::gz::sim::kNullEntity;
    ::gz::sim::Entity child_link = ::gz::sim::kNullEntity;
    bool disable_inheritance = false;

    auto operator<=>(const JointEdge&) const = default;
  };

  std::vector<JointEdge> last_detachable_joints_;
  bool needs_recompute_ = false;
};

}  // namespace intrinsic::simulation

#endif  // INTRINSIC_SIMULATION_GAZEBO_PLUGINS_DETACHABLE_JOINT_KINEMATIC_SYSTEM_H_
