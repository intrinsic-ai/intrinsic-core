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

#include "intrinsic/geometry/mesh/compute_mesh_stats.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/api/axis_aligned_bounding_box_3d.h"
#include "intrinsic/geometry/api/exact_geometry.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/internal/mesh/mesh.h"
#include "intrinsic/geometry/internal/mesh/mesh_volume.h"
#include "intrinsic/geometry/internal/mesh/remove_duplicate_vertices_from_mesh.h"
#include "intrinsic/geometry/mesh/mesh_stats.h"
#include "intrinsic/geometry/shapes/point_cloud.h"
#include "intrinsic/util/demangle.h"
#include "intrinsic/util/object_store/memoize.h"
#include "intrinsic/util/object_store/object_ref.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

constexpr double kCircumradiusAreaFactor = 4.0;
// Scale-invariant sin^2(theta) threshold (~1e-12 rad) below which a triangle is
// treated as collinear/degenerate when computing circumradius.
constexpr double kMinSinSqCollinear = 1e-24;

eigenmath::Vector3d ComputeVertexCentroid(const Mesh& mesh) {
  if (mesh.vertices().empty()) {
    return eigenmath::Vector3d::Zero();
  }
  eigenmath::Vector3d sum = eigenmath::Vector3d::Zero();
  for (const eigenmath::Vector3d& vertex : mesh.vertices()) {
    sum += vertex;
  }
  const double num_vertices = static_cast<double>(mesh.vertices().size());
  return sum / num_vertices;
}

// Returns the smallest triangle circumradius in `mesh`, or 0 if none are valid.
double ComputeMinCircumradius(const Mesh& mesh) {
  if (mesh.faces().empty()) {
    return 0.0;
  }
  double min_sq_circumradius = std::numeric_limits<double>::max();
  for (const Mesh::Face& face : mesh.faces()) {
    if (!HasDistinctVertexIndices(face)) {
      continue;
    }
    const eigenmath::Vector3d& p1 = mesh.vertex(face[0]);
    const eigenmath::Vector3d& p2 = mesh.vertex(face[1]);
    const eigenmath::Vector3d& p3 = mesh.vertex(face[2]);

    const eigenmath::Vector3d e1 = p2 - p1;
    const eigenmath::Vector3d e2 = p3 - p1;
    const double e1_sq = e1.squaredNorm();
    const double e2_sq = e2.squaredNorm();
    const double cross_sq = e1.cross(e2).squaredNorm();
    if (cross_sq <= kMinSinSqCollinear * e1_sq * e2_sq) {
      continue;
    }
    const eigenmath::Vector3d e3 = p3 - p2;
    const double sq_radius = (e1_sq * e2_sq * e3.squaredNorm()) /
                             (kCircumradiusAreaFactor * cross_sq);
    if (std::isfinite(sq_radius)) {
      min_sq_circumradius = std::min(min_sq_circumradius, sq_radius);
    }
  }

  return (min_sq_circumradius == std::numeric_limits<double>::max())
             ? 0.0
             : std::sqrt(min_sq_circumradius);
}

absl::StatusOr<MeshStats> ComputeMeshStatsImpl(const Mesh& mesh,
                                               AxisAlignedBoundingBox3d&& aabb,
                                               bool contains_primitives) {
  if (mesh.empty()) {
    return MeshStats();
  }
  if (!mesh.HasValidFaceIndices()) {
    return absl::InvalidArgumentError(
        "Mesh contains out-of-bounds vertex index.");
  }

  const Mesh deduped =
      RemoveDuplicateVerticesFromMesh(mesh, /*maybe_epsilon=*/std::nullopt);
  if (deduped.empty()) {
    return MeshStats();
  }

  const bool closed = IsClosedMesh(deduped);
  const eigenmath::Vector3d vertex_centroid = ComputeVertexCentroid(deduped);
  eigenmath::Vector3d volumetric_centroid = eigenmath::Vector3d::Zero();
  double volume = 0.0;
  if (closed) {
    INTR_ASSIGN_OR_RETURN(const MeshVolumeProperties vol,
                          ComputeMeshVolumeProperties(deduped));
    volumetric_centroid = vol.volumetric_centroid;
    volume = vol.signed_volume;
  }

  const int num_vertices = mesh.vertex_count();
  const int num_triangles = mesh.face_count();
  const double min_circumradius = ComputeMinCircumradius(deduped);
  return MeshStats{
      .vertex_centroid = vertex_centroid,
      .volumetric_centroid = volumetric_centroid,
      .num_vertices = num_vertices,
      .num_triangles = num_triangles,
      .closed = closed,
      .contains_primitives = contains_primitives,
      .volume = volume,
      .aabb = std::move(aabb),
      .min_circumradius = min_circumradius,
  };
}

class ComputeMeshStatsFunctor {
 public:
  explicit ComputeMeshStatsFunctor(bool contains_primitives)
      : contains_primitives_(contains_primitives) {}

  template <typename Geo>
  absl::StatusOr<MeshStats> operator()(const Geo& geo) const {
    LOG(WARNING) << "WARNING: intrinsic::ComputeMeshStatsFunctor "
                    "does not support\n"
                 << "operator()(const Geo&)) const, with \n"
                 << "Geo = " << Demangle<Geo>();
    return absl::InvalidArgumentError(
        "ComputeMeshStats does not support argument type.");
  }

  template <>
  absl::StatusOr<MeshStats> operator()(const ObjectRef<Mesh>& geo) const {
    INTR_ASSIGN_OR_RETURN(
        const auto stats,
        Memoize(
            MemoizeOptions("ComputeMeshStats-Mesh-v1"),
            [](const ObjectRef<Mesh>& geo,
               bool contains_primitives) -> absl::StatusOr<MeshStats> {
              AxisAlignedBoundingBox3d aabb;
              for (const auto& v : geo.Value().vertices()) {
                aabb.ExtendBy(v);
              }

              return ComputeMeshStatsImpl(geo.Value(), std::move(aabb),
                                          contains_primitives);
            },
            geo, contains_primitives_));
    return stats.Value();
  }

  template <>
  absl::StatusOr<MeshStats> operator()(const ObjectRef<PointCloud>& geo) const {
    return MeshStats();
  }

 private:
  bool contains_primitives_;
};

}  // namespace

absl::StatusOr<MeshStats> ComputeMeshStats(const Geometry& geo) {
  const bool has_primitives =
      !geo.GetExactGeometry().GetPrimitiveShapes().empty();

  INTR_ASSIGN_OR_RETURN(
      auto stats,
      geo.GetExactGeometry().visit(ComputeMeshStatsFunctor(has_primitives)));

  return stats;
}

}  // namespace intrinsic::geo
