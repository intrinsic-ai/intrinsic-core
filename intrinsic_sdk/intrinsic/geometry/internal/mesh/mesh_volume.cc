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

#include "intrinsic/geometry/internal/mesh/mesh_volume.h"

#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

#include "absl/algorithm/container.h"
#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/internal/mesh/mesh.h"
#include "intrinsic/geometry/internal/mesh/remove_duplicate_vertices_from_mesh.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

// Threshold on |6 * volume| below which a mesh is treated as zero-volume.
constexpr double kMinAbsVolume6 = 1e-18;
// Minimum vertices required to enclose a 3D volume (a tetrahedron).
constexpr size_t kMinClosedMeshVertices = 4;
// Number of directed half-edges contributed by each triangle face.
constexpr size_t kHalfEdgesPerTriangle = 3;
// Scalar triple product equals 6x the signed volume of a tetrahedron.
constexpr double kTetrahedronVolumeDivisor = 6.0;
// A tetrahedron's centroid is the average of its 4 vertices.
constexpr double kTetrahedronCentroidDivisor = 4.0;

}  // namespace

bool IsClosedMesh(const Mesh& mesh) {
  if (mesh.empty() || mesh.vertex_count() < kMinClosedMeshVertices ||
      !mesh.HasValidFaceIndices()) {
    return false;
  }

  const Mesh deduped =
      RemoveDuplicateVerticesFromMesh(mesh, /*maybe_epsilon=*/std::nullopt);
  if (deduped.empty() || deduped.vertex_count() < kMinClosedMeshVertices) {
    return false;
  }

  absl::flat_hash_set<std::pair<int, int>> directed_edges;
  directed_edges.reserve(deduped.face_count() * kHalfEdgesPerTriangle);
  for (const Mesh::Face& face : deduped.faces()) {
    if (!HasDistinctVertexIndices(face)) {
      continue;
    }
    if (!directed_edges.emplace(face[0], face[1]).second ||
        !directed_edges.emplace(face[1], face[2]).second ||
        !directed_edges.emplace(face[2], face[0]).second) {
      return false;
    }
  }
  if (directed_edges.empty()) {
    return false;
  }
  return absl::c_all_of(directed_edges, [&directed_edges](const auto& edge) {
    return directed_edges.contains({edge.second, edge.first});
  });
}

absl::StatusOr<MeshVolumeProperties> ComputeMeshVolumeProperties(
    const Mesh& mesh) {
  if (mesh.empty()) {
    return MeshVolumeProperties{};
  }
  if (!mesh.HasValidFaceIndices()) {
    return absl::InvalidArgumentError(
        "Mesh contains out-of-bounds face index.");
  }

  // Shift vertices relative to an arbitrary reference point to preserve
  // precision on meshes far from the origin. For a closed mesh, the choice of
  // reference point cancels out by the divergence theorem.
  std::optional<eigenmath::Vector3d> origin;
  // Accumulates 6 * signed_volume across tetrahedra (origin, v0, v1, v2).
  double total_vol_6 = 0.0;
  // Accumulates sum_i (6 * V_i) * (p0 + p1 + p2). Since each tetrahedron's
  // centroid is (p0 + p1 + p2) / 4, the common factor of 6 cancels when
  // dividing by (4 * total_vol_6).
  eigenmath::Vector3d weighted_centroid_sum = eigenmath::Vector3d::Zero();
  for (const Mesh::Face& face : mesh.faces()) {
    if (!HasDistinctVertexIndices(face)) {
      continue;
    }
    const eigenmath::Vector3d v0 = mesh.vertex(face[0]);
    const eigenmath::Vector3d v1 = mesh.vertex(face[1]);
    const eigenmath::Vector3d v2 = mesh.vertex(face[2]);
    if (!v0.allFinite() || !v1.allFinite() || !v2.allFinite()) {
      return absl::InvalidArgumentError(
          "Mesh contains non-finite vertex coordinates.");
    }
    if (!origin.has_value()) {
      origin = v0;
    }
    const eigenmath::Vector3d p0 = v0 - *origin;
    const eigenmath::Vector3d p1 = v1 - *origin;
    const eigenmath::Vector3d p2 = v2 - *origin;
    // Scalar triple product equals 6x the signed volume of the tetrahedron
    // formed by `origin` and the face (p0, p1, p2).
    const double signed_vol_6 = p0.dot(p1.cross(p2));
    total_vol_6 += signed_vol_6;
    weighted_centroid_sum += signed_vol_6 * (p0 + p1 + p2);
  }

  if (!std::isfinite(total_vol_6) || !weighted_centroid_sum.allFinite()) {
    return absl::InvalidArgumentError(
        "Mesh produced non-finite volume properties.");
  }
  // Treat zero/near-zero enclosed volume as degenerate to avoid dividing by
  // near-zero when computing the volumetric centroid.
  if (!origin.has_value() || std::abs(total_vol_6) <= kMinAbsVolume6) {
    return MeshVolumeProperties{};
  }

  const eigenmath::Vector3d centroid =
      *origin +
      weighted_centroid_sum / (kTetrahedronCentroidDivisor * total_vol_6);
  if (!centroid.allFinite()) {
    return absl::InvalidArgumentError(
        "Mesh produced non-finite volumetric centroid.");
  }
  return MeshVolumeProperties{
      .signed_volume = total_vol_6 / kTetrahedronVolumeDivisor,
      .volumetric_centroid = centroid,
  };
}

absl::StatusOr<double> ComputeSignedMeshVolume(const Mesh& mesh) {
  INTR_ASSIGN_OR_RETURN(const MeshVolumeProperties props,
                        ComputeMeshVolumeProperties(mesh));
  return props.signed_volume;
}

}  // namespace intrinsic::geo
