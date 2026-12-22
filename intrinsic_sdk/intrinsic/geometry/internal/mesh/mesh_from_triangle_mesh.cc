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

#include "intrinsic/geometry/internal/mesh/mesh_from_triangle_mesh.h"

#include <cstddef>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/geometry/shapes/triangle_mesh.h"

namespace intrinsic::geo {

absl::StatusOr<Mesh> MeshFromTriangleMesh(const TriangleMesh& triangle_mesh) {
  const auto& tm_vertices = triangle_mesh.getVertices();
  const auto& tm_triangles = triangle_mesh.getTriangles();

  Mesh::VertexCollection vertices(tm_vertices.begin(), tm_vertices.end());

  Mesh::FaceCollection faces;
  if (tm_triangles.size() % 3 == 0) {
    faces.reserve(tm_triangles.size() / 3);
    for (size_t i = 0; i < tm_triangles.size(); i += 3) {
      faces.emplace_back(static_cast<int>(tm_triangles[i]),
                         static_cast<int>(tm_triangles[i + 1]),
                         static_cast<int>(tm_triangles[i + 2]));
    }
  }

  return Mesh::Create(std::move(vertices), std::move(faces));
}

}  // namespace intrinsic::geo
