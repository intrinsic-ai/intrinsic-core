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

#include "intrinsic/world/objects/object_tree.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/component/attachment_component.h"
#include "intrinsic/world/entity.h"
#include "intrinsic/world/entity_id.h"
#include "intrinsic/world/hashing/hashing.h"
#include "intrinsic/world/objects/frame_internal.h"
#include "intrinsic/world/objects/kinematic_object_internal.h"
#include "intrinsic/world/objects/object_world.h"
#include "intrinsic/world/objects/object_world_creation_utils.h"
#include "intrinsic/world/objects/object_world_ids.h"
#include "intrinsic/world/objects/physical_object.h"
#include "intrinsic/world/objects/root_object.h"
#include "intrinsic/world/objects/simple_world_object_visitor.h"
#include "intrinsic/world/objects/world_object_internal.h"
#include "intrinsic/world/world.h"

namespace intrinsic::object_world {

namespace {

// An entity of a single object together with the data needed to place and
// name it in the object's entity forest.
struct ObjectEntity {
  AttachmentEntityId id;
  // Unset for the world's root entity.
  std::optional<AttachmentEntityId> parent_id;
  // Non-null when this entity backs a Frame of the object.
  const Frame* frame = nullptr;
  // Frame name if `frame != nullptr`, otherwise the entity's local name.
  std::string name;
};

// The entities of a single object, arranged as a forest according to their
// attachment parents.
//
// The roots are the entities whose attachment parent does not belong to the
// object (normally just the object's root entity). Entities of child objects
// are excluded, whereas frames of the object are included in-place since they
// are backed by entities of the object.
struct EntityForest {
  // Sorted with frames before non-frame entities, then by name (and id, since
  // local names need not be unique).
  std::vector<ObjectEntity> entities;
  // Children of each entity with children. Sorted like `entities`.
  WorldHashMap<AttachmentEntityId, std::vector<const ObjectEntity*>> children;
  // Sorted like `entities`.
  std::vector<const ObjectEntity*> roots;
};

absl::StatusOr<std::unique_ptr<EntityForest>> BuildEntityForest(
    const WorldObject& object) {
  const World& entity_world = object.GetEntityWorld();
  const WorldHashSet<AttachmentEntityId>& entity_ids = object.GetEntityIds();

  const std::vector<const Frame*> frames = object.GetFrames();
  WorldHashMap<AttachmentEntityId, const Frame*> frames_by_entity_id;
  frames_by_entity_id.reserve(frames.size());
  for (const Frame* frame : frames) {
    frames_by_entity_id.emplace(frame->GetEntityId(), frame);
  }

  auto forest = std::make_unique<EntityForest>();
  forest->entities.reserve(entity_ids.size());
  for (const AttachmentEntityId id : entity_ids) {
    INTR_ASSIGN_OR_RETURN(const WorldEntity* entity,
                          entity_world.GetEntityById(id));
    // The world's root entity has no parent.
    std::optional<AttachmentEntityId> parent_id;
    if (id != kRootEntityId) {
      INTR_ASSIGN_OR_RETURN(const AttachmentComponent* attachment,
                            entity->GetComponent<AttachmentComponent>());
      parent_id = attachment->GetParentId();
    }
    const auto frame_it = frames_by_entity_id.find(id);
    const Frame* frame =
        frame_it != frames_by_entity_id.end() ? frame_it->second : nullptr;
    std::string name =
        frame != nullptr ? frame->GetName().value() : entity->GetLocalName();
    forest->entities.push_back({.id = id,
                                .parent_id = parent_id,
                                .frame = frame,
                                .name = std::move(name)});
  }
  // Sorting once up front yields sorted roots and child lists below.
  absl::c_sort(forest->entities,
               [](const ObjectEntity& a, const ObjectEntity& b) {
                 const bool a_is_entity = a.frame == nullptr;
                 const bool b_is_entity = b.frame == nullptr;
                 return std::tie(a_is_entity, a.name, a.id) <
                        std::tie(b_is_entity, b.name, b.id);
               });

  for (const ObjectEntity& entity : forest->entities) {
    if (entity.parent_id.has_value() &&
        entity_ids.contains(*entity.parent_id)) {
      forest->children[*entity.parent_id].push_back(&entity);
    } else {
      forest->roots.push_back(&entity);
    }
  }
  return forest;
}

// An entity in the entity forest of its object.
struct EntityInForest {
  const ObjectEntity* entity;
  const EntityForest* forest;
};

// The object, frame or entity represented by a node.
using NodeSource =
    std::variant<const WorldObject*, const Frame*, EntityInForest>;

// Builds an ObjectTreeNode tree iteratively (depth-first with an explicit
// stack) so that stack usage does not depend on the depth of the world.
class ObjectTreeBuilder {
 public:
  explicit ObjectTreeBuilder(const ObjectTreeOptions& options)
      : options_(options) {}

  absl::StatusOr<ObjectTreeNode> Build(const WorldObject& root) {
    ObjectTreeNode tree;
    std::vector<PendingNode> stack = {
        {.node = &tree, .source = &root, .depth = 0}};
    while (!stack.empty()) {
      const PendingNode pending = stack.back();
      stack.pop_back();
      INTR_ASSIGN_OR_RETURN(std::vector<NodeSource> children,
                            FillNode(pending.source, *pending.node));
      if (children.empty()) {
        continue;
      }
      if (pending.depth >= kMaxObjectTreeDepth) {
        return absl::ResourceExhaustedError(absl::StrCat(
            "Object tree exceeds the maximum depth of ", kMaxObjectTreeDepth,
            " below node \"", pending.node->name, "\"."));
      }
      // Sized once and never resized afterwards, so pointers to the child
      // nodes remain valid while they are pending.
      pending.node->children.resize(children.size());
      for (size_t i = 0; i < children.size(); ++i) {
        stack.push_back({.node = &pending.node->children[i],
                         .source = children[i],
                         .depth = pending.depth + 1});
      }
    }
    return tree;
  }

 private:
  // A node whose fields and children are still to be filled in.
  struct PendingNode {
    ObjectTreeNode* node;
    NodeSource source;
    int depth;
  };

  // Fills in the fields of `node` (except for its children) from `source` and
  // returns the sources of its children in order.
  absl::StatusOr<std::vector<NodeSource>> FillNode(const NodeSource& source,
                                                   ObjectTreeNode& node) {
    if (const auto* object = std::get_if<const WorldObject*>(&source)) {
      return FillObjectNode(**object, node);
    }
    if (const auto* frame = std::get_if<const Frame*>(&source)) {
      return FillFrameNode(**frame, node);
    }
    return FillEntityNode(std::get<EntityInForest>(source), node);
  }

  absl::StatusOr<std::vector<NodeSource>> FillObjectNode(
      const WorldObject& object, ObjectTreeNode& node) {
    INTR_ASSIGN_OR_RETURN(const WorldObjectType type,
                          GetWorldObjectType(object));
    node.data = ObjectTreeNode::ObjectData{.type = type};
    node.id = object.GetId();
    node.name = object.GetName().value();

    std::vector<NodeSource> children;
    if (options_.include_entities) {
      INTR_ASSIGN_OR_RETURN(std::unique_ptr<EntityForest> forest,
                            BuildEntityForest(object));
      for (const ObjectEntity* root : forest->roots) {
        children.push_back(
            EntityInForest{.entity = root, .forest = forest.get()});
      }
      entity_forests_.push_back(std::move(forest));
    } else if (options_.include_frames) {
      for (const Frame* frame : object.GetChildFramesSorted()) {
        children.push_back(frame);
      }
    }
    for (const WorldObject* child : object.GetChildrenSorted()) {
      children.push_back(child);
    }
    return children;
  }

  static std::vector<NodeSource> FillFrameNode(const Frame& frame,
                                               ObjectTreeNode& node) {
    node.data = ObjectTreeNode::FrameData{};
    node.id = frame.GetId();
    node.name = frame.GetName().value();

    std::vector<NodeSource> children;
    for (const Frame* child : frame.GetChildFramesSorted()) {
      children.push_back(child);
    }
    return children;
  }

  static std::vector<NodeSource> FillEntityNode(const EntityInForest& source,
                                                ObjectTreeNode& node) {
    if (source.entity->frame != nullptr) {
      node.data = ObjectTreeNode::FrameData{};
      node.id = source.entity->frame->GetId();
    } else {
      node.data = ObjectTreeNode::EntityData{};
      node.id = ObjectWorldResourceIdForEntity(source.entity->id);
    }
    node.name = source.entity->name;

    std::vector<NodeSource> children;
    if (const auto it = source.forest->children.find(source.entity->id);
        it != source.forest->children.end()) {
      for (const ObjectEntity* child : it->second) {
        children.push_back(
            EntityInForest{.entity = child, .forest = source.forest});
      }
    }
    return children;
  }

  const ObjectTreeOptions& options_;
  // Keeps the entity forests referenced by pending nodes alive.
  std::vector<std::unique_ptr<EntityForest>> entity_forests_;
};

}  // namespace

absl::StatusOr<WorldObjectType> GetWorldObjectType(const WorldObject& object) {
  WorldObjectType type = WorldObjectType::kRoot;
  SimpleWorldObjectConstVisitor visitor(
      [&](const RootObject&) {
        type = WorldObjectType::kRoot;
        return absl::OkStatus();
      },
      [&](const PhysicalObject&) {
        type = WorldObjectType::kPhysicalObject;
        return absl::OkStatus();
      },
      [&](const KinematicObject&) {
        type = WorldObjectType::kKinematicObject;
        return absl::OkStatus();
      });
  INTR_RETURN_IF_ERROR(object.Accept(visitor));
  return type;
}

absl::StatusOr<ObjectTreeNode> BuildObjectTree(
    const ObjectWorld& world, const ObjectTreeOptions& options) {
  const WorldObject* root = nullptr;
  if (options.root_object_name.has_value()) {
    // Requires a globally unique name (`name_is_global_alias`) so at most one
    // subtree matches.
    INTR_ASSIGN_OR_RETURN(
        root, world.GetObject(WorldObjectName(*options.root_object_name)));
  } else {
    INTR_ASSIGN_OR_RETURN(root, world.GetObject(RootObjectId()));
  }
  return ObjectTreeBuilder(options).Build(*root);
}

}  // namespace intrinsic::object_world
