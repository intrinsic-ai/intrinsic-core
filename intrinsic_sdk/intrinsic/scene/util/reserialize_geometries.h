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

#ifndef INTRINSIC_SCENE_UTIL_RESERIALIZE_GEOMETRIES_H_
#define INTRINSIC_SCENE_UTIL_RESERIALIZE_GEOMETRIES_H_

#include "absl/status/status.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/world/proto/geometry_component.pb.h"

namespace intrinsic::scene_object {

// Re-serializes all named geometries in `geometry_component` in place from
// `source` to `target`, clearing legacy `geometries`.
//
// Updates `geometry_component` only if all geometries succeed; otherwise
// returns an error and leaves `geometry_component` unchanged (writes already
// sent to `target` are not rolled back). Returns `INVALID_ARGUMENT` if any
// `GeometrySet` has only legacy unnamed `geometries`.
absl::Status ReserializeGeometryComponent(
    intrinsic_proto::world::GeometryComponent& geometry_component,
    const geo::GeometryDeserializer& source, geo::GeometrySerializer& target);

// Re-serializes all link geometries in `scene_object` in place from `source` to
// `target` using `ReserializeGeometryComponent`.
//
// Updates `scene_object` only if all geometries succeed; otherwise returns an
// error and leaves `scene_object` unchanged (writes already sent to `target`
// are not rolled back).
absl::Status ReserializeSceneObjectGeometries(
    intrinsic_proto::scene_object::v1::SceneObject& scene_object,
    const geo::GeometryDeserializer& source, geo::GeometrySerializer& target);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_UTIL_RESERIALIZE_GEOMETRIES_H_
