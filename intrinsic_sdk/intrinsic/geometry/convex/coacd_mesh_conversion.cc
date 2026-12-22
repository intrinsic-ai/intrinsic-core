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

#include "intrinsic/geometry/convex/coacd_mesh_conversion.h"

#include <array>
#include <cstddef>
#include <limits>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "coacd.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/mesh/clean_mesh.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

// CoACD's `IsManifold()` builds a directed edge list of size `3 * face_count`
// indexed with signed `int`, and `BVH::BuildBVH()` allocates `2 * face_count`
// nodes using signed `int`.
constexpr size_t kMaxCoacdFaces = std::numeric_limits<int>::max() / 3;

// Verifies that CoACD's `Model::Normalize()` extent (`max - min`) and midpoint
// (`(max + min) / 2`) stay finite in `double`, leaving 2x extent headroom for
// `Model::Recover()` when `ManifoldPreprocess` pads normalized bounds past
// `[-1, 1]`.
absl::Status ValidateCompactedBounds(const Mesh& mesh) {
  if (mesh.vertex_count() == 0) {
    return absl::OkStatus();
  }
  eigenmath::Vector3d min_pt = mesh.vertex(0);
  eigenmath::Vector3d max_pt = min_pt;
  for (const eigenmath::Vector3d& point : mesh.vertices()) {
    min_pt = min_pt.cwiseMin(point);
    max_pt = max_pt.cwiseMax(point);
  }
  const eigenmath::Vector3d extent = max_pt - min_pt;
  const eigenmath::Vector3d sum = max_pt + min_pt;
  if (!extent.allFinite() || !sum.allFinite()) {
    return absl::InvalidArgumentError(
        "Mesh bounding-box extent or center overflows double precision.");
  }
  const eigenmath::Vector3d mid = 0.5 * sum;
  const double max_extent = extent.maxCoeff();
  if (!(mid.cwiseAbs() + eigenmath::Vector3d::Constant(max_extent))
           .allFinite()) {
    return absl::InvalidArgumentError(
        "Mesh bounding-box recovery bounds overflow double precision.");
  }
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<coacd::Mesh> CleanAndConvertToCoacdMesh(const Mesh& mesh) {
  if (mesh.face_count() > kMaxCoacdFaces) {
    return absl::InvalidArgumentError(absl::StrFormat(
        "Mesh has %zu faces, exceeding CoACD's int edge-list limit (%zu).",
        mesh.face_count(), kMaxCoacdFaces));
  }
  INTR_ASSIGN_OR_RETURN(const Mesh cleaned, CleanMesh(mesh));
  INTR_RETURN_IF_ERROR(ValidateCompactedBounds(cleaned));

  coacd::Mesh coacd_mesh;
  coacd_mesh.vertices.reserve(cleaned.vertex_count());
  for (const eigenmath::Vector3d& vertex : cleaned.vertices()) {
    coacd_mesh.vertices.push_back({vertex.x(), vertex.y(), vertex.z()});
  }
  coacd_mesh.indices.reserve(cleaned.face_count());
  for (const Mesh::Face& face : cleaned.faces()) {
    coacd_mesh.indices.push_back({face[0], face[1], face[2]});
  }
  return coacd_mesh;
}

absl::StatusOr<Mesh> FromCoacdMesh(const coacd::Mesh& coacd_mesh) {
  Mesh::VertexCollection vertices;
  vertices.reserve(coacd_mesh.vertices.size());
  for (const std::array<double, 3>& point : coacd_mesh.vertices) {
    vertices.emplace_back(point[0], point[1], point[2]);
  }
  Mesh::FaceCollection faces;
  faces.reserve(coacd_mesh.indices.size());
  for (const std::array<int, 3>& tri : coacd_mesh.indices) {
    faces.emplace_back(tri[0], tri[1], tri[2]);
  }
  // Remap Mesh::Create's InvalidArgumentError to InternalError since the
  // invalid geometry came from CoACD's output rather than caller input.
  absl::StatusOr<Mesh> result =
      Mesh::Create(std::move(vertices), std::move(faces));
  if (!result.ok()) {
    return absl::InternalError(absl::StrFormat(
        "CoACD produced an invalid mesh: %s", result.status().message()));
  }
  return result;
}

}  // namespace intrinsic::geo
