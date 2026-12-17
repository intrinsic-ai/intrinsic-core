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

#include "intrinsic/geometry/storage/multi_loader_geometry_library.h"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/proto/v1/material.pb.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/geometry/storage/in_memory_storage.h"

namespace intrinsic::geo {

MultiLoaderGeometryLibrary::MultiLoaderGeometryLibrary(
    std::vector<std::unique_ptr<GeometryLibrary>> read_libraries)
    : write_library_(GetMapGeometryLibrary()),
      read_libraries_(std::move(read_libraries)) {}

absl::StatusOr<Geometry> MultiLoaderGeometryLibrary::GetGeometry(
    const intrinsic_proto::geometry::v1::GeometryStorageRefs& geo_storage_refs,
    std::optional<intrinsic_proto::geometry::v1::MaterialProperties>
        material_properties) const {
  if (absl::StatusOr<Geometry> geo = write_library_->Deserializer().GetGeometry(
          geo_storage_refs, material_properties);
      !absl::IsNotFound(geo.status())) {
    return geo;
  }
  for (const std::unique_ptr<GeometryLibrary>& library : read_libraries_) {
    if (absl::StatusOr<Geometry> geo = library->Deserializer().GetGeometry(
            geo_storage_refs, material_properties);
        !absl::IsNotFound(geo.status())) {
      return geo;
    }
  }
  return absl::NotFoundError(
      "Could not find requested geometry in any of the composed libraries.");
}

absl::StatusOr<intrinsic_proto::geometry::v1::GeometryStorageRefs>
MultiLoaderGeometryLibrary::SaveGeometry(const Geometry& geometry,
                                         const SaveGeometryOptions& options) {
  return write_library_->Serializer().SaveGeometry(geometry, options);
}

}  // namespace intrinsic::geo
