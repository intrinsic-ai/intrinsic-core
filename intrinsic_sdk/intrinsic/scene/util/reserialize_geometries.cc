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

#include "intrinsic/scene/util/reserialize_geometries.h"

#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/geometry/storage/reserialize_geometry.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/proto/geometry_component.pb.h"

namespace intrinsic::scene_object {
namespace {

using GeometryComponentProto = ::intrinsic_proto::world::GeometryComponent;
using ::intrinsic::InvalidArgumentErrorBuilder;
using ::intrinsic::geo::GeometryDeserializer;
using ::intrinsic::geo::GeometrySerializer;
using ::intrinsic::geo::ReserializeTransformedGeometry;
using ::intrinsic_proto::scene_object::v1::Entity;
using ::intrinsic_proto::scene_object::v1::SceneObject;

// Pairs a link entity index with its re-serialized geometry component before
// committing updates back to the parent `SceneObject`.
struct StagedGeometryComponent {
  int entity_index;
  GeometryComponentProto component;
};

// Rejects any `GeometrySet` that carries only legacy unnamed `geometries`.
absl::Status ValidateGeometryComponent(
    const GeometryComponentProto& geometry_component) {
  for (const auto& [set_name, geo_set] :
       geometry_component.named_geometries()) {
    if (geo_set.named_geometries().empty() && !geo_set.geometries().empty()) {
      return InvalidArgumentErrorBuilder()
             << "Legacy unnamed GeometrySet.geometries is not supported in "
                "geometry set '"
             << set_name << "'.";
    }
  }
  return absl::OkStatus();
}

// Re-serializes a pre-validated `geometry_component` in place from `source` to
// `target`, clearing deprecated `geometries` entries.
absl::Status ReserializeValidatedGeometryComponent(
    GeometryComponentProto& geometry_component,
    const GeometryDeserializer& source, GeometrySerializer& target) {
  for (auto& [set_name, geo_set] :
       *geometry_component.mutable_named_geometries()) {
    for (auto& [geo_name, transformed_geo] :
         *geo_set.mutable_named_geometries()) {
      INTR_RETURN_IF_ERROR(
          ReserializeTransformedGeometry(transformed_geo, source, target))
          << " (geometry set '" << set_name << "', geometry '" << geo_name
          << "')";
    }
    geo_set.clear_geometries();
  }
  return absl::OkStatus();
}

}  // namespace

absl::Status ReserializeGeometryComponent(
    GeometryComponentProto& geometry_component,
    const GeometryDeserializer& source, GeometrySerializer& target) {
  INTR_RETURN_IF_ERROR(ValidateGeometryComponent(geometry_component));
  GeometryComponentProto updated = geometry_component;
  INTR_RETURN_IF_ERROR(
      ReserializeValidatedGeometryComponent(updated, source, target));
  geometry_component = std::move(updated);
  return absl::OkStatus();
}

absl::Status ReserializeSceneObjectGeometries(
    SceneObject& scene_object, const GeometryDeserializer& source,
    GeometrySerializer& target) {
  for (const Entity& entity : scene_object.entities()) {
    if (!entity.has_link() || !entity.link().has_geometry_component()) {
      continue;
    }
    INTR_RETURN_IF_ERROR(
        ValidateGeometryComponent(entity.link().geometry_component()))
        << " (entity '" << entity.name() << "')";
  }
  std::vector<StagedGeometryComponent> staged_components;
  staged_components.reserve(scene_object.entities_size());
  for (int i = 0; i < scene_object.entities_size(); ++i) {
    const Entity& entity = scene_object.entities(i);
    if (!entity.has_link() || !entity.link().has_geometry_component()) {
      continue;
    }
    GeometryComponentProto updated = entity.link().geometry_component();
    INTR_RETURN_IF_ERROR(
        ReserializeValidatedGeometryComponent(updated, source, target))
        << " (entity '" << entity.name() << "')";
    staged_components.push_back(
        {.entity_index = i, .component = std::move(updated)});
  }
  for (StagedGeometryComponent& staged : staged_components) {
    *scene_object.mutable_entities(staged.entity_index)
         ->mutable_link()
         ->mutable_geometry_component() = std::move(staged.component);
  }
  return absl::OkStatus();
}

}  // namespace intrinsic::scene_object
