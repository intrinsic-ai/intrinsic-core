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

#ifndef INTRINSIC_SKILLS_CC_GET_FOOTPRINT_CONTEXT_H_
#define INTRINSIC_SKILLS_CC_GET_FOOTPRINT_CONTEXT_H_

#include "absl/log/check.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/geometry/storage/geometry_library.h"  
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/world/objects/frame.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/objects/world_object.h"

namespace intrinsic {
namespace skills {

// Provides extra metadata and functionality for a Skill::GetFootprint call.
//
// It is provided by the skill service to a skill and allows access to the world
// and other services that a skill may use.
class GetFootprintContext {
 public:
  virtual ~GetFootprintContext() = default;

  // A unique identifier shared across all interactions with the Skill for a
  // single activation of a Skill node in a Process (including any preparation,
  // planning, or execution calls).
  virtual absl::string_view context_id() const = 0;

  // A client for interacting with the object world.
  virtual world::ObjectWorldClient& object_world() = 0;


  // The GeometryLibrary associated with this context.
  virtual GeometryLibrary& geometry_library() const = 0;


  // Returns the frame by name for an object corresponding to some equipment.
  //
  // The frame is sourced from the same world that's available via
  // object_world().
  virtual absl::StatusOr<world::Frame> GetFrameForEquipment(
      absl::string_view equipment_name, absl::string_view frame_name) = 0;

  // Returns the kinematic object that corresponds to this equipment.
  //
  // The kinematic object is sourced from the same world that's available via
  // object_world().
  virtual absl::StatusOr<world::KinematicObject> GetKinematicObjectForEquipment(
      absl::string_view equipment_name) = 0;

  // Returns the world object that corresponds to this equipment.
  //
  // The world object is sourced from the same world that's available via
  // object_world().
  virtual absl::StatusOr<world::WorldObject> GetObjectForEquipment(
      absl::string_view equipment_name) = 0;
};

}  // namespace skills
}  // namespace intrinsic

#endif  // INTRINSIC_SKILLS_CC_GET_FOOTPRINT_CONTEXT_H_
