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

#include "intrinsic/geometry/internal/conversion_utils/mesh_conversion.h"

#include <cstddef>
#include <utility>
#include <vector>

#include "CGAL/Polygon_mesh_processing/orient_polygon_soup.h"
#include "CGAL/Polygon_mesh_processing/polygon_soup_to_polygon_mesh.h"
#include "CGAL/Polygon_mesh_processing/repair_polygon_soup.h"
#include "CGAL/Surface_mesh/Surface_mesh.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/geometry/internal/conversion_utils/to_epic.h"
#include "intrinsic/geometry/internal/indexed_triangle_set_3/indexed_triangle_set_3.h"
#include "intrinsic/geometry/internal/surface_mesh_3/surface_mesh_3d.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

constexpr size_t kMaxCleanAttempts = 10;

struct PointHash {
  size_t operator()(const EpicPoint3& p) const {
    return absl::HashOf(p.x(), p.y(), p.z());
  }
};

struct PointEq {
  bool operator()(const EpicPoint3& p, const EpicPoint3& q) const {
    return p.x() == q.x() && p.y() == q.y() && p.z() == q.z();
  }
};

void PruneDegenerateFaces(const std::vector<EpicPoint3>& points,
                          std::vector<EpicIndexedTriangleSet3::Triple>& faces) {
  std::erase_if(faces, [&](const auto& t) {
    if (t.size() < 3) {
      return true;
    }
    return EpicTriangle3(points[t[0]], points[t[1]], points[t[2]])
        .is_degenerate();
  });
}
}  // namespace

EpicIndexedTriangleSet3 ToEpicIndexedTriangleSet3(const Mesh& mesh) {
  EpicIndexedTriangleSet3 indexed_triangle_set;
  using Pidx = EpicIndexedTriangleSet3::PointIndex;
  using Triple = EpicIndexedTriangleSet3::Triple;

  indexed_triangle_set.points().reserve(mesh.vertex_count());
  indexed_triangle_set.triples().reserve(mesh.face_count());

  // Make all points unique and remapping of vertices to points.
  absl::flat_hash_map<EpicPoint3, Pidx, PointHash, PointEq> point_to_index_map;
  for (int i = 0; i < mesh.vertex_count(); ++i) {
    EpicPoint3 epic_point = EpicPoint3(
        mesh.vertices()[i][0], mesh.vertices()[i][1], mesh.vertices()[i][2]);
    if (point_to_index_map.count(epic_point) == 0) {
      Pidx idx = indexed_triangle_set.points().size();
      indexed_triangle_set.points().push_back(epic_point);
      point_to_index_map.insert_or_assign(point_to_index_map.end(), epic_point,
                                          idx);
    }
  }

  // Update vertex indices in faces according to map generated above.
  Triple triple = EpicIndexedTriangleSet3::MakeTriple(0, 0, 0);
  for (int i = 0; i < mesh.face_count(); ++i) {
    for (int j = 0; j < 3; ++j) {
      auto vdx = mesh.faces()[i][j];
      EpicPoint3 epic_point =
          EpicPoint3(mesh.vertices()[vdx][0], mesh.vertices()[vdx][1],
                     mesh.vertices()[vdx][2]);
      triple[j] = point_to_index_map.at(epic_point);
    }
    indexed_triangle_set.triples().push_back(triple);
  }

  return indexed_triangle_set;
}

absl::StatusOr<EpicIndexedTriangleSet3> ToEpicIndexedTriangleSet3(
    const EpicSurfaceMesh3& surface_mesh) {
  INTR_ASSIGN_OR_RETURN(Mesh mesh, ToMesh(surface_mesh));
  return ToEpicIndexedTriangleSet3(mesh);
}

const CleanMeshOptions& CleanMeshOptions::Strict() {
  static constexpr CleanMeshOptions options;
  return options;
}

const CleanMeshOptions& CleanMeshOptions::BestEffort() {
  static constexpr CleanMeshOptions options{
      .require_polygon_mesh = false,
  };
  return options;
}

absl::Status CleanMesh(EpicIndexedTriangleSet3& indexed_triangle_set,
                       const CleanMeshOptions& options) {
  namespace PMP = CGAL::Polygon_mesh_processing;
  auto& points = indexed_triangle_set.points();
  auto& faces = indexed_triangle_set.triples();

  for (const auto& face : faces) {
    for (const auto& idx : face) {
      if (idx >= points.size()) {
        return absl::InvalidArgumentError(
            "Indexed triangle set contains out-of-bounds face vertex indices.");
      }
    }
  }

  if (options.prune_degenerate_faces) {
    PruneDegenerateFaces(points, faces);
  }
  if (options.prune_isolated_points) {
    PMP::remove_isolated_points_in_polygon_soup(points, faces);
  }
  if (options.merge_duplicate_points) {
    PMP::merge_duplicate_points_in_polygon_soup(points, faces);
  }
  if (options.merge_duplicate_faces) {
    PMP::merge_duplicate_polygons_in_polygon_soup(
        points, faces, CGAL::parameters::require_same_orientation(true));
  }
  PMP::repair_polygon_soup(points, faces);
  if (options.orient_normals) {
    PMP::orient_polygon_soup(points, faces);
  }

  bool is_polygon_mesh = PMP::is_polygon_soup_a_polygon_mesh(faces);
  if (options.require_polygon_mesh && !is_polygon_mesh) {
    return absl::InvalidArgumentError(
        "Mesh contains non-manifold or unorientable geometry and could not be "
        "repaired into a valid 2-manifold surface mesh.");
  }
  return absl::OkStatus();
}

absl::Status CleanMesh(EpicIndexedTriangleSet3& indexed_triangle_set) {
  return CleanMesh(indexed_triangle_set, CleanMeshOptions::Strict());
}

absl::Status ProcessMeshUntilClean(
    EpicIndexedTriangleSet3& indexed_triangle_set,
    const CleanMeshOptions& options) {
  size_t clean_attempts = 0;
  absl::Status status = CleanMesh(indexed_triangle_set, options);
  while (clean_attempts < kMaxCleanAttempts && !status.ok()) {
    status = CleanMesh(indexed_triangle_set, options);
    clean_attempts++;
  }
  return status;
}

absl::StatusOr<EpicSurfaceMesh3> ToEpicSurfaceMesh3WithCleaning(
    const Mesh& mesh, const CleanMeshOptions& options) {
  if (!options.require_polygon_mesh) {
    return absl::InvalidArgumentError(
        "ToEpicSurfaceMesh3WithCleaning requires require_polygon_mesh to be "
        "true because EpicSurfaceMesh3 strictly requires a 2-manifold "
        "structure.");
  }
  EpicIndexedTriangleSet3 indexed_triangle_set =
      ToEpicIndexedTriangleSet3(mesh);
  INTR_RETURN_IF_ERROR(ProcessMeshUntilClean(indexed_triangle_set, options));
  return ToEpicSurfaceMesh3(indexed_triangle_set);
}

EpicSurfaceMesh3 ToEpicSurfaceMesh3(const Mesh& mesh) {
  return ToEpicSurfaceMesh3(ToEpicIndexedTriangleSet3(mesh));
}

absl::StatusOr<Mesh> ToMesh(const EpicSurfaceMesh3& surface_mesh) {
  if (!surface_mesh.is_valid()) {
    return absl::InvalidArgumentError("Surface mesh is not valid.");
  }

  Mesh::VertexCollection vertices;
  vertices.reserve(surface_mesh.number_of_vertices());

  // While in most cases the identity map for vertex and face indices would be
  // sufficient, this is not the case for surface_meshes with deleted vertices
  // and faces, e.g. after a deduplication step.
  // Map from surface mesh vertex index to new vertex index.
  absl::flat_hash_map<EpicSurfaceMesh3::Vertex_index, int> map_vdx;
  for (auto v : surface_mesh.vertices()) {
    map_vdx[v] = vertices.size();
    vertices.emplace_back(surface_mesh.point(v)[0], surface_mesh.point(v)[1],
                          surface_mesh.point(v)[2]);
  }

  Mesh::FaceCollection faces;
  faces.reserve(surface_mesh.number_of_faces());
  for (auto f : surface_mesh.faces()) {
    auto he = surface_mesh.halfedge(f);
    auto i = map_vdx[surface_mesh.target(he)];
    he = surface_mesh.next(he);
    auto j = map_vdx[surface_mesh.target(he)];
    he = surface_mesh.next(he);
    auto k = map_vdx[surface_mesh.target(he)];
    faces.emplace_back(i, j, k);
  }
  return Mesh::Create(std::move(vertices), std::move(faces));
}

absl::StatusOr<Mesh> ToMesh(const EpicIndexedTriangleSet3& set) {
  Mesh::VertexCollection vertices;
  vertices.reserve(set.points().size());
  for (const auto& p : set.points()) {
    vertices.emplace_back(p[0], p[1], p[2]);
  }
  Mesh::FaceCollection faces;
  faces.reserve(set.triples().size());
  for (const auto& triple : set.triples()) {
    faces.emplace_back(triple[0], triple[1], triple[2]);
  }
  return Mesh::Create(std::move(vertices), std::move(faces));
}

}  // namespace intrinsic::geo
