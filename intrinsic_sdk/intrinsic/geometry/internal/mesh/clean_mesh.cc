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

#include "intrinsic/geometry/internal/mesh/clean_mesh.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/internal/mesh/mesh.h"

namespace intrinsic::geo {
namespace {

constexpr Mesh::IndexType kUnmappedVertex = -1;

// Unique vertices paired with a per-input-vertex index table.
struct WeldedVertices {
  std::vector<Mesh::IndexType> remap;
  Mesh::VertexCollection vertices;
};

// Canonicalizes `-0.0` to `+0.0` and welds exact duplicate vertices.
WeldedVertices WeldExactVertices(const Mesh& mesh) {
  const size_t vertex_count = mesh.vertex_count();
  WeldedVertices welded;
  welded.remap.resize(vertex_count);
  welded.vertices.reserve(vertex_count);
  absl::flat_hash_map<std::array<double, 3>, Mesh::IndexType> vertex_to_index;
  vertex_to_index.reserve(vertex_count);

  const auto canonicalize_zero = [](double value) {
    return value == 0.0 ? 0.0 : value;
  };
  for (size_t i = 0; i < vertex_count; ++i) {
    const eigenmath::Vector3d& vertex = mesh.vertex(i);
    const std::array<double, 3> key = {canonicalize_zero(vertex.x()),
                                       canonicalize_zero(vertex.y()),
                                       canonicalize_zero(vertex.z())};
    const auto [iter, inserted] = vertex_to_index.emplace(
        key, static_cast<Mesh::IndexType>(welded.vertices.size()));
    if (inserted) {
      welded.vertices.emplace_back(key[0], key[1], key[2]);
    }
    welded.remap[i] = iter->second;
  }
  return welded;
}

// Removes vertices not referenced by any surviving face and remaps face
// indices in first-appearance order.
Mesh CompactVertices(const Mesh::VertexCollection& vertices,
                     const Mesh::FaceCollection& faces) {
  if (faces.empty()) {
    return {};
  }

  Mesh::VertexCollection compacted_vertices;
  compacted_vertices.reserve(std::min(vertices.size(), faces.size() * 3));
  Mesh::FaceCollection compacted_faces;
  compacted_faces.reserve(faces.size());

  std::vector<Mesh::IndexType> remap(vertices.size(), kUnmappedVertex);
  const auto map_vertex = [&remap, &compacted_vertices,
                           &vertices](Mesh::IndexType idx) {
    Mesh::IndexType& mapped = remap[idx];
    if (mapped == kUnmappedVertex) {
      mapped = static_cast<Mesh::IndexType>(compacted_vertices.size());
      compacted_vertices.push_back(vertices[idx]);
    }
    return mapped;
  };

  for (const Mesh::Face& face : faces) {
    const Mesh::IndexType vertex0 = map_vertex(face[0]);
    const Mesh::IndexType vertex1 = map_vertex(face[1]);
    const Mesh::IndexType vertex2 = map_vertex(face[2]);
    compacted_faces.emplace_back(vertex0, vertex1, vertex2);
  }
  return {std::move(compacted_vertices), std::move(compacted_faces)};
}

bool ShouldDropDegenerateFace(const Mesh::VertexCollection& vertices,
                              const Mesh::Face& face,
                              DegenerateFacePolicy policy) {
  switch (policy) {
    case DegenerateFacePolicy::kKeep:
      return false;
    case DegenerateFacePolicy::kDropRepeatedIndex:
      return !HasDistinctVertexIndices(face);
    case DegenerateFacePolicy::kDropCollinear:
      return IsDegenerateTriangle(vertices, face);
  }
  return false;
}

// Remaps face indices through `remap` (if non-null) and drops degenerate or
// duplicate faces according to `options`.
Mesh::FaceCollection FilterFaces(const Mesh& mesh,
                                 const Mesh::VertexCollection& working_vertices,
                                 const std::vector<Mesh::IndexType>* remap,
                                 const MeshCleaningOptions& options) {
  Mesh::FaceCollection filtered_faces;
  filtered_faces.reserve(mesh.face_count());
  absl::flat_hash_set<std::array<Mesh::IndexType, 3>> seen_faces;
  if (options.drop_duplicate_faces) {
    seen_faces.reserve(mesh.face_count());
  }

  for (const Mesh::Face& face : mesh.faces()) {
    const Mesh::Face remapped =
        remap != nullptr ? Mesh::Face((*remap)[face[0]], (*remap)[face[1]],
                                      (*remap)[face[2]])
                         : face;
    if (ShouldDropDegenerateFace(working_vertices, remapped,
                                 options.degenerate_face_policy)) {
      continue;
    }
    if (options.drop_duplicate_faces) {
      std::array<Mesh::IndexType, 3> sorted_key = {remapped[0], remapped[1],
                                                   remapped[2]};
      std::ranges::sort(sorted_key);
      if (!seen_faces.insert(sorted_key).second) {
        continue;
      }
    }
    filtered_faces.push_back(remapped);
  }
  return filtered_faces;
}

}  // namespace

absl::StatusOr<Mesh> CleanMesh(const Mesh& mesh,
                               const MeshCleaningOptions& options) {
  if (mesh.vertex_count() >
      static_cast<size_t>(std::numeric_limits<Mesh::IndexType>::max())) {
    return absl::InvalidArgumentError(
        absl::StrFormat("Mesh has %zu vertices, exceeding Mesh index limit.",
                        mesh.vertex_count()));
  }
  if (!mesh.HasValidFaceIndices()) {
    return absl::InvalidArgumentError(
        "Mesh contains out-of-bounds face vertex indices.");
  }
  if (!mesh.HasFiniteVertices()) {
    return absl::InvalidArgumentError(
        "Mesh contains non-finite vertex coordinates.");
  }

  std::optional<WeldedVertices> welded;
  if (options.weld_duplicate_vertices) {
    welded = WeldExactVertices(mesh);
  }
  const Mesh::VertexCollection& working_vertices =
      welded.has_value() ? welded->vertices : mesh.vertices();

  Mesh::FaceCollection filtered_faces =
      FilterFaces(mesh, working_vertices,
                  welded.has_value() ? &welded->remap : nullptr, options);

  if (options.compact_isolated_vertices) {
    return CompactVertices(working_vertices, filtered_faces);
  }
  if (welded.has_value()) {
    return Mesh(std::move(welded->vertices), std::move(filtered_faces));
  }
  return Mesh(Mesh::VertexCollection(mesh.vertices()),
              std::move(filtered_faces));
}

}  // namespace intrinsic::geo
