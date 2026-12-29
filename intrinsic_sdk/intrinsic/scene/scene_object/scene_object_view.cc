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

#include "intrinsic/scene/scene_object/scene_object_view.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/scene/conversion/scene_object_model_utils.h"
#include "intrinsic/scene/proto/v1/collision_rules.pb.h"
#include "intrinsic/scene/validate/scene_object_validation.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/proto/kinematics_component.pb.h"

namespace intrinsic::scene_object {
namespace {

using ::intrinsic_proto::FromProtoNormalized;
using ::intrinsic_proto::scene_object::v1::CollisionEntityPair;
using ::intrinsic_proto::scene_object::v1::CollisionExclusionRule;
using ::intrinsic_proto::world::KinematicsComponent;

// Returns true if `pair` matches `(link_a, link_b)` in either order (where an
// empty `entity_name` acts as a wildcard matching any entity).
bool RulePairMatches(const CollisionEntityPair& pair, absl::string_view link_a,
                     absl::string_view link_b) {
  const absl::string_view left = pair.left_entity().entity_name();
  const absl::string_view right = pair.right_entity().entity_name();
  return ((left.empty() || left == link_a) &&
          (right.empty() || right == link_b)) ||
         ((left.empty() || left == link_b) &&
          (right.empty() || right == link_a));
}

// Walks `view.GetParent` upward from `name` (exclusive) and returns the nearest
// ancestor `Entity` with `has_link()`, or nullptr if none exists.
const SceneObjectView::Entity* FindParentLink(const SceneObjectView& view,
                                              absl::string_view name) {
  for (const SceneObjectView::Entity* parent = view.GetParent(name);
       parent != nullptr; parent = view.GetParent(parent->name())) {
    if (parent->has_link()) {
      return parent;
    }
  }
  return nullptr;
}

// Returns true when `name` identifies an existing non-fixed joint entity in
// `view`.
bool IsMovableJoint(const SceneObjectView& view, absl::string_view name) {
  const SceneObjectView::Entity* const entity = view.FindEntity(name);
  return entity != nullptr && entity->has_joint() &&
         entity->joint().kinematics_component().motion_type() !=
             KinematicsComponent::MOTION_TYPE_FIXED;
}

// Computes `parent_t_entity` for a non-root `entity` under `joint_values`.
absl::StatusOr<Pose3d> ResolveLocalEntityPose(
    const SceneObjectView& view, const SceneObjectView::Entity& entity,
    const absl::flat_hash_map<absl::string_view, double>& joint_values) {
  if (IsMovableJoint(view, entity.name())) {
    const auto joint_it = joint_values.find(entity.name());
    INTR_ASSIGN_OR_RETURN(
        const Pose3d pose,
        joint_it != joint_values.end()
            ? ResolveJointEntityPose(entity, joint_it->second)
            : ResolveJointEntityPose(entity),
        _ << "Cannot compute the pose of joint '" << entity.name() << "'");
    return pose;
  }

  if (entity.has_parent_t_this()) {
    return FromProtoNormalized(entity.parent_t_this());
  }

  if (entity.has_joint()) {
    INTR_ASSIGN_OR_RETURN(
        const Pose3d pose, ResolveJointEntityPose(entity),
        _ << "Cannot compute the pose of joint '" << entity.name() << "'");
    return pose;
  }

  return Pose3d::Identity();
}

}  // namespace

absl::StatusOr<SceneObjectView> SceneObjectView::Create(
    SceneObject scene_object_value) {
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object_value));

  SceneObjectView view(
      std::make_unique<const SceneObject>(std::move(scene_object_value)));
  const SceneObject& scene_object = *view.scene_object_;
  const int num_entities = scene_object.entities_size();

  view.nodes_.resize(num_entities);
  view.index_by_name_.reserve(num_entities);
  for (int i = 0; i < num_entities; ++i) {
    const Entity& entity = scene_object.entities(i);
    view.nodes_[i].entity = &entity;
    view.index_by_name_.emplace(entity.name(), i);
  }

  // Validation guarantees a single root and that all parents exist.
  //
  // `children_end` temporarily holds the number of children of each node; it
  // is turned into a proper slice bound below.
  int root_index = -1;
  for (int i = 0; i < num_entities; ++i) {
    const absl::string_view parent_name = view.nodes_[i].entity->parent_name();
    if (parent_name.empty()) {
      root_index = i;
      continue;
    }
    const int parent_index = view.index_by_name_.at(parent_name);
    view.nodes_[i].parent_index = parent_index;
    ++view.nodes_[parent_index].children_end;
  }
  view.root_ = view.nodes_[root_index].entity;

  // Computes contiguous child slices in `children_` (counting sort by parent).
  //
  // The exclusive prefix sum over the child counts gives the start of each
  // node's slice. `children_end` is reset to the slice start so that it serves
  // as the write cursor of the slice in the next loop.
  int offset = 0;
  for (Node& node : view.nodes_) {
    const int num_children = node.children_end;
    node.children_begin = offset;
    node.children_end = offset;
    offset += num_children;
  }
  // Places each node index into its parent's slice, in proto order. Advancing
  // the write cursor of every slice once per child leaves `children_end` at
  // `children_begin + num_children`, i.e., the final half-open slice bound.
  // Every entity except the root is the child of exactly one node, so the
  // slices exactly fill the `num_entities - 1` entries (validation guarantees
  // `num_entities >= 1`).
  std::vector<int> child_indices(num_entities - 1);
  for (int i = 0; i < num_entities; ++i) {
    const int parent_index = view.nodes_[i].parent_index;
    if (parent_index >= 0) {
      child_indices[view.nodes_[parent_index].children_end++] = i;
    }
  }
  // Depth-first pre-order traversal. Uses an explicit stack to support deep
  // entity trees. The stack holds node indices still to be visited in reverse
  // visiting order, interleaved with exit markers `~idx` (negative) that are
  // popped once the whole subtree of `idx` has been emitted. On visiting a
  // node, its children are sorted by entity name and written to `children_`.
  view.children_.resize(num_entities - 1);
  view.tree_order_.reserve(num_entities);
  const absl::Span<int> child_indices_span = absl::MakeSpan(child_indices);
  std::vector<int> stack = {root_index};
  while (!stack.empty()) {
    const int top = stack.back();
    stack.pop_back();
    // Bitwise complement maps every index `idx >= 0` to `~idx = -idx - 1 < 0`
    // (in particular `~0 == -1`), so exit markers never collide with node
    // indices and `~top` recovers the index.
    if (top < 0) {
      // All descendants of `~top` were emitted after it, so the current size
      // of `tree_order_` is the exclusive end of its subtree.
      view.nodes_[~top].subtree_end = static_cast<int>(view.tree_order_.size());
      continue;
    }
    Node& node = view.nodes_[top];
    node.subtree_begin = static_cast<int>(view.tree_order_.size());
    // The parent was visited before its children (pre-order), so its depth is
    // already final.
    if (node.parent_index >= 0) {
      node.depth = view.nodes_[node.parent_index].depth + 1;
    }
    view.tree_order_.push_back(node.entity);
    // Each node is popped exactly once, so each child slice is sorted exactly
    // once. Entity names are unique, so the resulting order is deterministic
    // and independent of the proto order.
    std::ranges::sort(
        child_indices_span.subspan(node.children_begin,
                                   node.children_end - node.children_begin),
        std::less<>(), [&](int idx) -> absl::string_view {
          return view.nodes_[idx].entity->name();
        });
    // The exit marker is pushed below the children so that it is popped only
    // after the entire subtree of `top` has been emitted.
    stack.push_back(~top);
    // Children are pushed in reverse name order so that the child with the
    // smallest name is popped (visited) first. `children_` mirrors the sorted
    // slice of `child_indices` at the same positions.
    for (int child_idx = node.children_end - 1;
         child_idx >= node.children_begin; --child_idx) {
      view.children_[child_idx] = view.nodes_[child_indices[child_idx]].entity;
      stack.push_back(child_indices[child_idx]);
    }
  }

  return view;
}

const SceneObjectView::Entity* SceneObjectView::FindEntity(
    absl::string_view name) const {
  const auto entity_it = index_by_name_.find(name);
  return entity_it == index_by_name_.end() ? nullptr
                                           : nodes_[entity_it->second].entity;
}

const SceneObjectView::Entity* SceneObjectView::GetParent(
    absl::string_view name) const {
  const auto entity_it = index_by_name_.find(name);
  if (entity_it == index_by_name_.end()) {
    return nullptr;
  }
  const int parent_index = nodes_[entity_it->second].parent_index;
  return parent_index < 0 ? nullptr : nodes_[parent_index].entity;
}

absl::Span<const SceneObjectView::Entity* const> SceneObjectView::GetChildren(
    absl::string_view name) const {
  const auto entity_it = index_by_name_.find(name);
  if (entity_it == index_by_name_.end()) {
    return {};
  }
  const Node& node = nodes_[entity_it->second];
  return absl::MakeConstSpan(children_).subspan(
      node.children_begin, node.children_end - node.children_begin);
}

absl::Span<const SceneObjectView::Entity* const>
SceneObjectView::GetSubtreeInTreeOrder(absl::string_view name) const {
  const auto entity_it = index_by_name_.find(name);
  if (entity_it == index_by_name_.end()) {
    return {};
  }
  const Node& node = nodes_[entity_it->second];
  return absl::MakeConstSpan(tree_order_)
      .subspan(node.subtree_begin, node.subtree_end - node.subtree_begin);
}

std::vector<const SceneObjectView::Entity*> SceneObjectView::FilterEntities(
    absl::FunctionRef<bool(const Entity&)> predicate) const {
  std::vector<const Entity*> result;
  std::ranges::copy_if(
      tree_order_, std::back_inserter(result),
      [predicate](const Entity* entity) { return predicate(*entity); });
  return result;
}

bool SceneObjectView::IsInSubtree(absl::string_view name,
                                  absl::string_view subtree_root) const {
  const auto entity_it = index_by_name_.find(name);
  if (entity_it == index_by_name_.end()) {
    return false;
  }
  const auto root_it = index_by_name_.find(subtree_root);
  if (root_it == index_by_name_.end()) {
    return false;
  }
  const int pos = nodes_[entity_it->second].subtree_begin;
  const Node& root_node = nodes_[root_it->second];
  return root_node.subtree_begin <= pos && pos < root_node.subtree_end;
}

std::vector<const SceneObjectView::Entity*> SceneObjectView::GetPathFromRoot(
    absl::string_view name) const {
  const auto entity_it = index_by_name_.find(name);
  if (entity_it == index_by_name_.end()) {
    return {};
  }
  const Node* node = &nodes_[entity_it->second];
  std::vector<const Entity*> path(node->depth + 1);
  for (int i = node->depth; i >= 0; --i) {
    path[i] = node->entity;
    if (node->parent_index >= 0) {
      node = &nodes_[node->parent_index];
    }
  }
  return path;
}

absl::StatusOr<bool> SceneObjectView::IsCollisionExcluded(
    absl::string_view link_a, absl::string_view link_b) const {
  const Entity* const entity_a = FindEntity(link_a);
  if (entity_a == nullptr) {
    return absl::NotFoundError(
        absl::StrCat("Entity '", link_a, "' does not exist in scene object."));
  }
  const Entity* const entity_b = FindEntity(link_b);
  if (entity_b == nullptr) {
    return absl::NotFoundError(
        absl::StrCat("Entity '", link_b, "' does not exist in scene object."));
  }
  if (entity_a == entity_b || entity_a->entity_type_case() != Entity::kLink ||
      entity_b->entity_type_case() != Entity::kLink ||
      FindParentLink(*this, link_a) == entity_b ||
      FindParentLink(*this, link_b) == entity_a) {
    return true;
  }

  bool excluded = false;
  for (const CollisionExclusionRule& rule :
       scene_object_->collision_rules().exclusion_rules()) {
    if (RulePairMatches(rule.entity_pair(), link_a, link_b)) {
      excluded = rule.is_excluded();
    }
  }
  return excluded;
}

absl::StatusOr<Pose3d> SceneObjectView::GetPoseInParent(
    absl::string_view entity_name) const {
  const auto entity_it = index_by_name_.find(entity_name);
  if (entity_it == index_by_name_.end()) {
    return absl::NotFoundError(absl::StrCat(
        "Entity '", entity_name, "' does not exist in scene object."));
  }
  const Node& node = nodes_[entity_it->second];
  if (node.parent_index < 0) {
    return Pose3d::Identity();
  }
  return ResolveLocalEntityPose(*this, *node.entity, /*joint_values=*/{});
}

absl::StatusOr<Pose3d> SceneObjectView::GetRelativePose(
    absl::string_view target_entity, absl::string_view source_entity) const {
  if (!HasEntity(target_entity)) {
    return absl::NotFoundError(absl::StrCat(
        "Entity '", target_entity, "' does not exist in scene object."));
  }
  if (!HasEntity(source_entity)) {
    return absl::NotFoundError(absl::StrCat(
        "Entity '", source_entity, "' does not exist in scene object."));
  }
  if (target_entity == source_entity) {
    return Pose3d::Identity();
  }
  using RootPoseMap = absl::flat_hash_map<absl::string_view, Pose3d>;
  INTR_ASSIGN_OR_RETURN(const RootPoseMap root_poses, GetRootPoses());
  return root_poses.at(target_entity).inverse() * root_poses.at(source_entity);
}

absl::StatusOr<absl::flat_hash_map<absl::string_view, Pose3d>>
SceneObjectView::GetRootPoses() const {
  return GetRootPosesWithJointValues(/*joint_values=*/{});
}

absl::StatusOr<absl::flat_hash_map<absl::string_view, Pose3d>>
SceneObjectView::GetRootPosesWithJointValues(
    const absl::flat_hash_map<absl::string_view, double>& joint_values) const {
  for (const auto& [joint_name, value] : joint_values) {
    if (!IsMovableJoint(*this, joint_name) || !std::isfinite(value)) {
      return absl::InvalidArgumentError(
          absl::StrCat("Invalid joint value override for '", joint_name, "'."));
    }
  }

  // `tree_order_` visits every parent before its children, so the parent's pose
  // is always known when a child is reached.
  std::vector<Pose3d> root_t_node(nodes_.size(), Pose3d::Identity());
  absl::flat_hash_map<absl::string_view, Pose3d> root_poses;
  root_poses.reserve(nodes_.size());
  for (const Entity* entity : tree_order_) {
    const int index = index_by_name_.at(entity->name());
    const int parent_index = nodes_[index].parent_index;
    if (parent_index >= 0) {
      INTR_ASSIGN_OR_RETURN(
          const Pose3d parent_t_entity,
          ResolveLocalEntityPose(*this, *entity, joint_values));
      root_t_node[index] = root_t_node[parent_index] * parent_t_entity;
    }
    root_poses.emplace(entity->name(), root_t_node[index]);
  }
  return root_poses;
}

}  // namespace intrinsic::scene_object
