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

#include "intrinsic/simulation/gazebo/plugins/detachable_joint_kinematic_system.h"

#include <algorithm>
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "gz/math/Vector3.hh"
#include "gz/sim/Entity.hh"
#include "gz/sim/EntityComponentManager.hh"
#include "gz/sim/Link.hh"
#include "gz/sim/Model.hh"
#include "gz/sim/System.hh"
#include "gz/sim/Types.hh"
#include "gz/sim/Util.hh"
#include "gz/sim/components/AngularVelocity.hh"
#include "gz/sim/components/ChildLinkName.hh"
#include "gz/sim/components/DetachableJoint.hh"
#include "gz/sim/components/Joint.hh"
#include "gz/sim/components/JointType.hh"
#include "gz/sim/components/Kinematic.hh"
#include "gz/sim/components/LinearVelocity.hh"
#include "gz/sim/components/Model.hh"
#include "gz/sim/components/ParentLinkName.hh"
#include "intrinsic/simulation/gazebo/components/detachable_joint_kinematic_components.h"
#include "intrinsic/simulation/gazebo/plugins/link_device_util.h"
#include "intrinsic/simulation/gazebo/plugins/priority_constants.h"
#include "sdf/Joint.hh"

namespace intrinsic::simulation {
namespace {

using ::gz::sim::Entity;
using ::gz::sim::EntityComponentManager;
using ::gz::sim::kNullEntity;

constexpr int kMaxAncestryDepth = 32;

struct JointEdge {
  Entity joint = kNullEntity;
  Entity parent_link = kNullEntity;
  Entity child_link = kNullEntity;

  auto operator<=>(const JointEdge&) const = default;
};

struct PromotionCause {
  Entity joint = kNullEntity;
  Entity parent_link = kNullEntity;
  Entity child_link = kNullEntity;
};

Entity ResolveJointLink(absl::string_view link_name, Entity joint_model,
                        const EntityComponentManager& ecm) {
  if (link_name == "world" || joint_model == kNullEntity) {
    return kNullEntity;
  }
  absl::StatusOr<Entity> link = GetLinkEntityFromRelativeScopedName(
      link_name, kLinkDeviceLinkNameScopeSeparator, joint_model, ecm);
  return link.ok() ? *link : kNullEntity;
}

bool HasStaticAncestorModel(Entity entity, const EntityComponentManager& ecm) {
  Entity current = ecm.ParentEntity(entity);
  for (int depth = 0; depth < kMaxAncestryDepth && current != kNullEntity;
       ++depth) {
    if (ecm.Component<::gz::sim::components::Model>(current) != nullptr &&
        ::gz::sim::Model(current).Static(ecm)) {
      return true;
    }
    current = ecm.ParentEntity(current);
  }
  return false;
}

std::optional<bool> EffectiveKinematic(Entity link,
                                       const EntityComponentManager& ecm) {
  if (const auto* cmd =
          ecm.Component<::gz::sim::components::KinematicCmd>(link);
      cmd != nullptr) {
    return cmd->Data();
  }
  return ecm.ComponentData<::gz::sim::components::Kinematic>(link);
}

struct StructuralGraph {
  // Undirected adjacency across all structural joints (fixed, prismatic,
  // revolute, ball, etc.) between valid non-world links.
  absl::flat_hash_map<Entity, std::vector<Entity>> joint_adj;
  // Links rigidly anchored to "world" via one or more FIXED structural joints.
  absl::flat_hash_set<Entity> world_fixed_links;
  // Models (and their ancestor models) containing at least one world-fixed
  // link, plus static models. Model-containment expansion does not blindly
  // traverse across grounded models.
  absl::flat_hash_set<Entity> grounded_models;
};

StructuralGraph BuildStructuralGraph(const EntityComponentManager& ecm) {
  StructuralGraph graph;
  absl::flat_hash_map<Entity, std::vector<Entity>> fixed_adj;
  std::deque<Entity> world_fixed_queue;

  ecm.Each<::gz::sim::components::Joint, ::gz::sim::components::JointType,
           ::gz::sim::components::ParentLinkName,
           ::gz::sim::components::ChildLinkName>(
      [&](const Entity& joint, const ::gz::sim::components::Joint*,
          const ::gz::sim::components::JointType* type,
          const ::gz::sim::components::ParentLinkName* parent_name,
          const ::gz::sim::components::ChildLinkName* child_name) -> bool {
        const Entity joint_model = ecm.ParentEntity(joint);
        const bool is_fixed = type->Data() == ::sdf::JointType::FIXED;
        if (parent_name->Data() == "world") {
          if (is_fixed) {
            const Entity child =
                ResolveJointLink(child_name->Data(), joint_model, ecm);
            if (child != kNullEntity &&
                graph.world_fixed_links.insert(child).second) {
              world_fixed_queue.push_back(child);
            }
          }
          return true;
        }
        if (child_name->Data() == "world") {
          if (is_fixed) {
            const Entity parent =
                ResolveJointLink(parent_name->Data(), joint_model, ecm);
            if (parent != kNullEntity &&
                graph.world_fixed_links.insert(parent).second) {
              world_fixed_queue.push_back(parent);
            }
          }
          return true;
        }
        const Entity parent =
            ResolveJointLink(parent_name->Data(), joint_model, ecm);
        const Entity child =
            ResolveJointLink(child_name->Data(), joint_model, ecm);
        if (parent != kNullEntity && child != kNullEntity) {
          graph.joint_adj[parent].push_back(child);
          graph.joint_adj[child].push_back(parent);
          if (is_fixed) {
            fixed_adj[parent].push_back(child);
            fixed_adj[child].push_back(parent);
          }
        }
        return true;
      });

  while (!world_fixed_queue.empty()) {
    const Entity current = world_fixed_queue.front();
    world_fixed_queue.pop_front();
    auto it = fixed_adj.find(current);
    if (it == fixed_adj.end()) {
      continue;
    }
    for (const Entity neighbor : it->second) {
      if (graph.world_fixed_links.insert(neighbor).second) {
        world_fixed_queue.push_back(neighbor);
      }
    }
  }

  for (const Entity link : graph.world_fixed_links) {
    Entity current = ecm.ParentEntity(link);
    for (int depth = 0; depth < kMaxAncestryDepth && current != kNullEntity;
         ++depth) {
      if (ecm.Component<::gz::sim::components::Model>(current) != nullptr) {
        graph.grounded_models.insert(current);
      }
      current = ecm.ParentEntity(current);
    }
  }

  ecm.Each<::gz::sim::components::Model>(
      [&](const Entity& model, const ::gz::sim::components::Model*) -> bool {
        if (::gz::sim::Model(model).Static(ecm)) {
          graph.grounded_models.insert(model);
        }
        return true;
      });

  return graph;
}

// Returns the outermost non-grounded ancestor Model of `link`, or kNullEntity
// if `link`'s immediate parent is grounded or not a Model.
Entity TopNonGroundedModel(Entity link, const EntityComponentManager& ecm,
                           const absl::flat_hash_set<Entity>& grounded_models) {
  Entity top = kNullEntity;
  Entity current = ecm.ParentEntity(link);
  for (int depth = 0; depth < kMaxAncestryDepth && current != kNullEntity;
       ++depth) {
    if (ecm.Component<::gz::sim::components::Model>(current) == nullptr) {
      break;
    }
    if (grounded_models.contains(current)) {
      break;
    }
    top = current;
    current = ecm.ParentEntity(current);
  }
  return top;
}

// Recursively appends all links of `model` and its non-grounded nested models.
void CollectNonGroundedModelLinks(
    Entity model, const EntityComponentManager& ecm,
    const absl::flat_hash_set<Entity>& grounded_models,
    std::vector<Entity>& out_links, int depth = 0) {
  if (depth >= kMaxAncestryDepth || grounded_models.contains(model)) {
    return;
  }
  const ::gz::sim::Model gz_model(model);
  const std::vector<Entity> model_links = gz_model.Links(ecm);
  out_links.insert(out_links.end(), model_links.begin(), model_links.end());
  for (const Entity nested : gz_model.Models(ecm)) {
    CollectNonGroundedModelLinks(nested, ecm, grounded_models, out_links,
                                 depth + 1);
  }
}

void ZeroLinkVelocity(Entity link, EntityComponentManager& ecm) {
  ::gz::sim::Link gz_link(link);
  gz_link.SetLinearVelocity(ecm, ::gz::math::Vector3d::Zero);
  gz_link.SetAngularVelocity(ecm, ::gz::math::Vector3d::Zero);
  // Clear any enabled ECM velocity components directly: once the link stops
  // moving, Physics::ChangedLinks will not emit it again so those components
  // would otherwise retain stale pre-detach velocities.
  auto zero_if_present = [&]<typename ComponentT>() {
    if (auto* comp = ecm.Component<ComponentT>(link); comp != nullptr) {
      comp->Data() = ::gz::math::Vector3d::Zero;
      ecm.SetChanged(link, ComponentT::typeId,
                     ::gz::sim::ComponentState::OneTimeChange);
    }
  };
  zero_if_present
      .template operator()<::gz::sim::components::WorldLinearVelocity>();
  zero_if_present
      .template operator()<::gz::sim::components::WorldAngularVelocity>();
  zero_if_present.template operator()<::gz::sim::components::LinearVelocity>();
  zero_if_present.template operator()<::gz::sim::components::AngularVelocity>();
}

std::string DescribeLink(Entity link, const EntityComponentManager& ecm) {
  if (link == kNullEntity || !ecm.HasEntity(link)) {
    return "<entity " + std::to_string(link) + ">";
  }
  std::string name = ::gz::sim::scopedName(link, ecm);
  return name.empty() ? ("<entity " + std::to_string(link) + ">") : name;
}

}  // namespace

KinematicReconcileResult ReconcileDetachableJointKinematics(
    EntityComponentManager& ecm) {
  KinematicReconcileResult result;

  std::vector<JointEdge> current_joints;
  absl::flat_hash_set<Entity> active_child_models;
  ecm.Each<::gz::sim::components::DetachableJoint>(
      [&](const Entity& joint,
          const ::gz::sim::components::DetachableJoint* comp) -> bool {
        const auto& info = comp->Data();
        if (info.parentLink == kNullEntity || info.childLink == kNullEntity ||
            !ecm.HasEntity(info.parentLink) || !ecm.HasEntity(info.childLink)) {
          return true;
        }
        if (const Entity child_top_model =
                ::gz::sim::topLevelModel(info.childLink, ecm);
            child_top_model != kNullEntity) {
          active_child_models.insert(child_top_model);
        }
        if (ecm.Component<DisableKinematicInheritance>(joint) != nullptr) {
          return true;
        }
        current_joints.push_back(JointEdge{
            .joint = joint,
            .parent_link = info.parentLink,
            .child_link = info.childLink,
        });
        return true;
      });

  std::sort(current_joints.begin(), current_joints.end());

  absl::flat_hash_map<Entity, PromotionCause> should_be_promoted;
  if (!current_joints.empty()) {
    const StructuralGraph structural_graph = BuildStructuralGraph(ecm);
    auto is_static_or_fixed = [&](Entity link) -> bool {
      return structural_graph.world_fixed_links.contains(link) ||
             HasStaticAncestorModel(link, ecm);
    };

    absl::flat_hash_map<Entity, std::vector<JointEdge>> detachable_children;
    for (const JointEdge& edge : current_joints) {
      detachable_children[edge.parent_link].push_back(edge);
    }

    struct QueueEntry {
      Entity link = kNullEntity;
      PromotionCause cause;
    };

    absl::flat_hash_set<Entity> visited;
    absl::flat_hash_set<Entity> expanded_models;
    std::deque<QueueEntry> queue;
    for (const JointEdge& edge : current_joints) {
      if (!ecm.HasEntity(edge.parent_link) ||
          ecm.Component<PromotedKinematicLink>(edge.parent_link) != nullptr ||
          is_static_or_fixed(edge.parent_link)) {
        continue;
      }
      const std::optional<bool> parent_kinematic =
          EffectiveKinematic(edge.parent_link, ecm);
      if (!parent_kinematic.has_value()) {
        result.has_uninitialized_links = true;
        continue;
      }
      if (!*parent_kinematic && visited.insert(edge.child_link).second) {
        queue.push_back(QueueEntry{
            .link = edge.child_link,
            .cause =
                PromotionCause{
                    .joint = edge.joint,
                    .parent_link = edge.parent_link,
                    .child_link = edge.child_link,
                },
        });
      }
    }

    while (!queue.empty()) {
      const QueueEntry entry = queue.front();
      queue.pop_front();
      const Entity link = entry.link;
      if (!ecm.HasEntity(link) || is_static_or_fixed(link)) {
        continue;
      }
      const std::optional<bool> link_kinematic = EffectiveKinematic(link, ecm);
      if (!link_kinematic.has_value()) {
        result.has_uninitialized_links = true;
      } else if (ecm.Component<PromotedKinematicLink>(link) != nullptr ||
                 *link_kinematic) {
        should_be_promoted.emplace(link, entry.cause);
      }

      if (auto it = structural_graph.joint_adj.find(link);
          it != structural_graph.joint_adj.end()) {
        for (const Entity neighbor : it->second) {
          if (!is_static_or_fixed(neighbor) &&
              visited.insert(neighbor).second) {
            queue.push_back(QueueEntry{.link = neighbor, .cause = entry.cause});
          }
        }
      }

      const Entity top_model =
          TopNonGroundedModel(link, ecm, structural_graph.grounded_models);
      if (top_model != kNullEntity &&
          expanded_models.insert(top_model).second) {
        std::vector<Entity> model_links;
        CollectNonGroundedModelLinks(
            top_model, ecm, structural_graph.grounded_models, model_links);
        for (const Entity model_link : model_links) {
          if (!is_static_or_fixed(model_link) &&
              visited.insert(model_link).second) {
            queue.push_back(
                QueueEntry{.link = model_link, .cause = entry.cause});
          }
        }
      }

      if (auto it = detachable_children.find(link);
          it != detachable_children.end()) {
        for (const JointEdge& child_edge : it->second) {
          if (!is_static_or_fixed(child_edge.child_link) &&
              visited.insert(child_edge.child_link).second) {
            queue.push_back(QueueEntry{
                .link = child_edge.child_link,
                .cause =
                    PromotionCause{
                        .joint = child_edge.joint,
                        .parent_link = child_edge.parent_link,
                        .child_link = child_edge.child_link,
                    },
            });
          }
        }
      }
    }
  }

  for (const auto& [link, cause] : should_be_promoted) {
    if (auto* existing = ecm.Component<PromotedKinematicLink>(link);
        existing != nullptr) {
      // If the original promoting joint was removed while another active
      // dynamic-parent path keeps this link promoted (e.g. dual-arm handoff),
      // refresh the recorded provenance so later demotion logs cite the
      // remaining joint while preserving `original_kinematic`.
      if (existing->Data().joint != cause.joint &&
          !ecm.HasEntity(existing->Data().joint)) {
        existing->Data().joint = cause.joint;
        existing->Data().parent_link_name =
            DescribeLink(cause.parent_link, ecm);
        existing->Data().child_link_name = DescribeLink(cause.child_link, ecm);
      }
      continue;
    }
    const bool original_kinematic =
        EffectiveKinematic(link, ecm).value_or(true);
    const std::string link_name = DescribeLink(link, ecm);
    const std::string parent_name = DescribeLink(cause.parent_link, ecm);
    const std::string child_name = DescribeLink(cause.child_link, ecm);

    ecm.CreateComponent(link, PromotedKinematicLink(PromotedKinematicLinkData{
                                  .original_kinematic = original_kinematic,
                                  .joint = cause.joint,
                                  .parent_link_name = parent_name,
                                  .child_link_name = child_name,
                              }));
    ecm.RemoveComponent<PendingKinematicVelocityReset>(link);
    ::gz::sim::Link(link).SetKinematic(ecm, false);
    result.promoted_links.push_back(link);

    LOG(INFO) << "Promoting kinematic link '" << link_name
              << "' to dynamic via DetachableJoint " << cause.joint
              << " (parent '" << parent_name << "' -> child '" << child_name
              << "').";
  }

  struct RestoreEntry {
    Entity link = kNullEntity;
    PromotedKinematicLinkData data;
  };
  std::vector<RestoreEntry> links_to_restore;
  ecm.Each<PromotedKinematicLink>(
      [&](const Entity& link, const PromotedKinematicLink* comp) -> bool {
        if (!should_be_promoted.contains(link)) {
          links_to_restore.push_back(
              RestoreEntry{.link = link, .data = comp->Data()});
        }
        return true;
      });

  absl::flat_hash_set<Entity> zeroed_this_call;
  for (const RestoreEntry& entry : links_to_restore) {
    const Entity link = entry.link;
    const std::string link_name = DescribeLink(link, ecm);
    ::gz::sim::Link(link).SetKinematic(ecm, entry.data.original_kinematic);
    ecm.RemoveComponent<PromotedKinematicLink>(link);
    result.restored_links.push_back(link);

    if (entry.data.original_kinematic) {
      // Zero velocity immediately so the link does not drift even if it
      // remains attached to a kinematic parent. If its top-level model is still
      // the child of another active DetachableJoint, also schedule a deferred
      // zero once that remaining joint is removed.
      ZeroLinkVelocity(link, ecm);
      result.zeroed_links.push_back(link);
      zeroed_this_call.insert(link);

      const Entity top_model = ::gz::sim::topLevelModel(link, ecm);
      if (top_model != kNullEntity && active_child_models.contains(top_model)) {
        ecm.CreateComponent(link, PendingKinematicVelocityReset());
      }
    }

    LOG(INFO) << "Restoring link '" << link_name << "' to kinematic="
              << (entry.data.original_kinematic ? "true" : "false")
              << " after DetachableJoint " << entry.data.joint << " (parent '"
              << entry.data.parent_link_name << "' -> child '"
              << entry.data.child_link_name
              << "') no longer connects it to a dynamic parent.";
  }

  std::vector<Entity> pending_to_zero;
  ecm.Each<PendingKinematicVelocityReset>(
      [&](const Entity& link, const PendingKinematicVelocityReset*) -> bool {
        if (zeroed_this_call.contains(link)) {
          return true;
        }
        const Entity top_model = ::gz::sim::topLevelModel(link, ecm);
        if (top_model == kNullEntity ||
            !active_child_models.contains(top_model)) {
          pending_to_zero.push_back(link);
        }
        return true;
      });
  for (const Entity link : pending_to_zero) {
    ZeroLinkVelocity(link, ecm);
    ecm.RemoveComponent<PendingKinematicVelocityReset>(link);
    result.zeroed_links.push_back(link);
  }

  return result;
}

void SetLinkNativeKinematic(Entity link, bool kinematic,
                            EntityComponentManager& ecm) {
  if (link == kNullEntity || !ecm.HasEntity(link)) {
    return;
  }
  if (auto* promoted = ecm.Component<PromotedKinematicLink>(link);
      promoted != nullptr) {
    if (!kinematic) {
      // Adopt as natively dynamic: remove promotion tracking so the link stays
      // dynamic after detach.
      ecm.RemoveComponent<PromotedKinematicLink>(link);
      ecm.RemoveComponent<PendingKinematicVelocityReset>(link);
      if (EffectiveKinematic(link, ecm) != false) {
        ::gz::sim::Link(link).SetKinematic(ecm, false);
      }
    } else {
      // Remain dynamic while attached; ensure detach restores kinematic=true.
      promoted->Data().original_kinematic = true;
    }
    return;
  }
  if (!kinematic) {
    ecm.RemoveComponent<PendingKinematicVelocityReset>(link);
  }
  ::gz::sim::Link(link).SetKinematic(ecm, kinematic);
}

void DetachableJointKinematicSystem::Configure(
    const ::gz::sim::Entity& entity,
    const std::shared_ptr<const ::sdf::Element>&, EntityComponentManager& ecm,
    ::gz::sim::EventManager&) {
  ecm.CreateComponent(entity, HybridPhysicsMode());
}

::gz::sim::System::PriorityType
DetachableJointKinematicSystem::ConfigurePriority() {
  return plugins::kDetachableJointKinematicSystemPriority;
}

void DetachableJointKinematicSystem::PreUpdate(const ::gz::sim::UpdateInfo&,
                                               EntityComponentManager& ecm) {
  std::vector<JointEdge> current_joints;
  ecm.Each<::gz::sim::components::DetachableJoint>(
      [&](const Entity& joint,
          const ::gz::sim::components::DetachableJoint* comp) -> bool {
        const auto& info = comp->Data();
        if (info.parentLink == kNullEntity || info.childLink == kNullEntity ||
            !ecm.HasEntity(info.parentLink) || !ecm.HasEntity(info.childLink)) {
          return true;
        }
        current_joints.push_back(JointEdge{
            .joint = joint,
            .parent_link = info.parentLink,
            .child_link = info.childLink,
            .disable_inheritance =
                ecm.Component<DisableKinematicInheritance>(joint) != nullptr,
        });
        return true;
      });

  bool any_promoted = false;
  ecm.Each<PromotedKinematicLink>(
      [&](const Entity&, const PromotedKinematicLink*) -> bool {
        any_promoted = true;
        return false;
      });

  bool any_pending_velocity_reset = false;
  ecm.Each<PendingKinematicVelocityReset>(
      [&](const Entity&, const PendingKinematicVelocityReset*) -> bool {
        any_pending_velocity_reset = true;
        return false;
      });

  if (current_joints.empty() && !any_promoted && !any_pending_velocity_reset) {
    last_detachable_joints_.clear();
    needs_recompute_ = false;
    return;
  }

  std::sort(current_joints.begin(), current_joints.end());

  bool any_kinematic_cmd = false;
  ecm.Each<::gz::sim::components::KinematicCmd>(
      [&](const Entity&, const ::gz::sim::components::KinematicCmd*) -> bool {
        any_kinematic_cmd = true;
        return false;
      });

  const bool flush_pending_without_joints =
      any_pending_velocity_reset && current_joints.empty();
  if (!needs_recompute_ && current_joints == last_detachable_joints_ &&
      !flush_pending_without_joints && !any_kinematic_cmd) {
    return;
  }

  const KinematicReconcileResult result =
      ReconcileDetachableJointKinematics(ecm);

  last_detachable_joints_ = std::move(current_joints);
  needs_recompute_ = result.has_uninitialized_links;
}

}  // namespace intrinsic::simulation
