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

#include "intrinsic/geometry/internal/mesh/triangle_mesh_riegeli_coder.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/proto/v1/triangle_mesh.pb.h"
#include "intrinsic/geometry/shapes/triangle_mesh.h"

namespace intrinsic::geo {

absl::StatusOr<intrinsic_proto::geometry::v1::TriangleMesh> ToProto(
    const TriangleMesh& triangle_mesh) {
  intrinsic_proto::geometry::v1::TriangleMesh result;
  const auto& vertices = triangle_mesh.getVertices();
  const auto& triangles = triangle_mesh.getTriangles();

  constexpr size_t kCoordsPerVertex = 3;
  constexpr size_t kMaxVertices =
      std::numeric_limits<int>::max() / kCoordsPerVertex;
  constexpr size_t kMaxFaces = std::numeric_limits<int>::max();
  if (vertices.size() > kMaxVertices || triangles.size() > kMaxFaces) {
    return absl::InvalidArgumentError(
        "Triangle mesh exceeds maximum proto size");
  }

  result.mutable_vertices()->Reserve(
      static_cast<int>(vertices.size() * kCoordsPerVertex));
  for (const auto& vertex : vertices) {
    result.add_vertices(vertex.x());
    result.add_vertices(vertex.y());
    result.add_vertices(vertex.z());
  }

  result.mutable_faces()->Reserve(static_cast<int>(triangles.size()));
  for (const unsigned int triangle_index : triangles) {
    result.add_faces(static_cast<int32_t>(triangle_index));
  }

  return result;
}

absl::StatusOr<TriangleMesh> ToShape(
    const intrinsic_proto::geometry::v1::TriangleMesh& proto) {
  if (proto.vertices_size() % 3 != 0) {
    return absl::DataLossError("Vertices size must be multiple of 3");
  }
  if (proto.faces_size() % 3 != 0) {
    return absl::DataLossError("Faces size must be multiple of 3");
  }

  std::vector<eigenmath::Vector3d> vertices;
  vertices.reserve(proto.vertices_size() / 3);
  for (int i = 0; i < proto.vertices_size(); i += 3) {
    vertices.emplace_back(proto.vertices(i), proto.vertices(i + 1),
                          proto.vertices(i + 2));
  }

  std::vector<unsigned int> triangles;
  triangles.reserve(proto.faces_size());
  for (int i = 0; i < proto.faces_size(); ++i) {
    triangles.push_back(proto.faces(i));
  }

  return TriangleMesh(std::move(vertices), std::move(triangles));
}

}  // namespace intrinsic::geo
