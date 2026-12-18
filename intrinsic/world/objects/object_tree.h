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

#ifndef INTRINSIC_WORLD_OBJECTS_OBJECT_TREE_H_
#define INTRINSIC_WORLD_OBJECTS_OBJECT_TREE_H_

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"
#include "intrinsic/world/objects/object_world.h"
#include "intrinsic/world/objects/object_world_ids.h"
#include "intrinsic/world/objects/world_object_internal.h"

namespace intrinsic::object_world {

// Concrete type of a WorldObject.
enum class WorldObjectType {
  kRoot,
  kPhysicalObject,
  kKinematicObject,
};

// Returns the concrete type of `object`.
absl::StatusOr<WorldObjectType> GetWorldObjectType(const WorldObject& object);

// Maximum depth of a tree returned by BuildObjectTree() (the root has depth 0).
inline constexpr int kMaxObjectTreeDepth = 1000;

// A node in the tree of objects (and optionally frames and entities) of an
// ObjectWorld.
struct ObjectTreeNode {
  // Data specific to nodes representing objects.
  struct ObjectData {
    WorldObjectType type = WorldObjectType::kPhysicalObject;
  };
  // Data specific to nodes representing frames.
  struct FrameData {};
  // Data specific to nodes representing non-frame entities.
  struct EntityData {};

  // Kind of the node together with its kind-specific data. Note that a
  // default-constructed node represents a physical object.
  std::variant<ObjectData, FrameData, EntityData> data;
  // Id of the object, frame or entity, matching the corresponding id in the
  // World proto.
  ObjectWorldResourceId id;
  // Name of the object or frame, or local name of the entity.
  std::string name;
  // Child nodes, ordered frames, then entities, then child objects. Siblings of
  // the same kind are sorted by name (and id, for entities).
  std::vector<ObjectTreeNode> children;
};

// Options controlling the content of BuildObjectTree().
struct ObjectTreeOptions {
  // If set, only the subtree rooted at the object with this globally unique
  // name is built. If not set, the whole world (starting at the root object)
  // is built.
  std::optional<std::string> root_object_name;
  // Whether frames are included (implied by `include_entities`).
  bool include_frames = true;
  // Whether entities (including frames) are included under each object.
  bool include_entities = false;
};

// Returns the tree of objects (and optionally frames and entities) of the
// given ObjectWorld.
absl::StatusOr<ObjectTreeNode> BuildObjectTree(
    const ObjectWorld& world, const ObjectTreeOptions& options = {});

}  // namespace intrinsic::object_world

#endif  // INTRINSIC_WORLD_OBJECTS_OBJECT_TREE_H_
