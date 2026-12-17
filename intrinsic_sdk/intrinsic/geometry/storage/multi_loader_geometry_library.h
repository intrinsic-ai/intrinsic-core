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

#ifndef INTRINSIC_GEOMETRY_STORAGE_MULTI_LOADER_GEOMETRY_LIBRARY_H_
#define INTRINSIC_GEOMETRY_STORAGE_MULTI_LOADER_GEOMETRY_LIBRARY_H_

#include <memory>
#include <optional>
#include <vector>

#include "absl/status/statusor.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/proto/v1/material.pb.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/geometry/storage/in_memory_storage.h"

namespace intrinsic::geo {

// A GeometryLibrary that saves new geometries into an in-memory library and
// reads geometries from that in-memory library first, falling back to each of
// the given read-only libraries in order.
//
// Lookups stop at the first library that returns either a geometry or an error
// other than NotFound.
class MultiLoaderGeometryLibrary : public GeometryLibrary,
                                   private GeometrySerializer,
                                   private GeometryDeserializer {
 public:
  explicit MultiLoaderGeometryLibrary(
      std::vector<std::unique_ptr<GeometryLibrary>> read_libraries);

  const GeometryDeserializer& Deserializer() const override { return *this; }
  GeometrySerializer& Serializer() override { return *this; }

  absl::StatusOr<Geometry> GetGeometry(
      const intrinsic_proto::geometry::v1::GeometryStorageRefs&
          geo_storage_refs,
      std::optional<intrinsic_proto::geometry::v1::MaterialProperties>
          material_properties) const override;

  absl::StatusOr<intrinsic_proto::geometry::v1::GeometryStorageRefs>
  SaveGeometry(const Geometry& geometry,
               const SaveGeometryOptions& options) override;

 private:
  std::unique_ptr<MapGeometryLibrary> write_library_;
  std::vector<std::unique_ptr<GeometryLibrary>> read_libraries_;
};

}  // namespace intrinsic::geo

namespace intrinsic {
using ::intrinsic::geo::MultiLoaderGeometryLibrary;
}  // namespace intrinsic

#endif  // INTRINSIC_GEOMETRY_STORAGE_MULTI_LOADER_GEOMETRY_LIBRARY_H_
