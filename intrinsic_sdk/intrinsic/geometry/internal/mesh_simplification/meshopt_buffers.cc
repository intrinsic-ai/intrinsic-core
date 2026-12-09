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

#include "intrinsic/geometry/internal/mesh_simplification/meshopt_buffers.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "intrinsic/geometry/internal/mesh/mesh.h"

namespace intrinsic::geo {

absl::StatusOr<MeshoptBuffers> ToMeshoptBuffers(const Mesh& mesh) {
  const size_t vertex_count = mesh.vertex_count();
  const size_t face_count = mesh.face_count();
  constexpr double kMaxFloat = std::numeric_limits<float>::max();

  MeshoptBuffers buffers;
  buffers.vertex_positions.resize(vertex_count * 3);
  for (size_t i = 0; i < vertex_count; ++i) {
    const auto& v = mesh.vertex(i);
    if (!v.allFinite() || v.cwiseAbs().maxCoeff() > kMaxFloat) {
      return absl::InvalidArgumentError(absl::StrFormat(
          "Mesh vertex %zu (%g, %g, %g) has coordinates that are non-finite "
          "or outside float range.",
          i, v.x(), v.y(), v.z()));
    }
    buffers.vertex_positions[i * 3] = static_cast<float>(v.x());
    buffers.vertex_positions[i * 3 + 1] = static_cast<float>(v.y());
    buffers.vertex_positions[i * 3 + 2] = static_cast<float>(v.z());
  }

  buffers.indices.resize(face_count * 3);
  for (size_t i = 0; i < face_count; ++i) {
    const auto& f = mesh.face(i);
    for (int corner = 0; corner < 3; ++corner) {
      if (f[corner] < 0 || static_cast<size_t>(f[corner]) >= vertex_count) {
        return absl::InvalidArgumentError(absl::StrFormat(
            "Mesh face %zu references out-of-bounds vertex index %d "
            "(vertex_count=%zu).",
            i, f[corner], vertex_count));
      }
      buffers.indices[i * 3 + corner] = static_cast<uint32_t>(f[corner]);
    }
  }

  return buffers;
}

Mesh FromMeshoptBuffers(const MeshoptBuffers& buffers) {
  const size_t vertex_count = buffers.vertex_positions.size() / 3;
  const size_t index_count = buffers.indices.size();

  Mesh::VertexCollection vertices;
  vertices.reserve(vertex_count);
  for (size_t i = 0; i < vertex_count; ++i) {
    vertices.emplace_back(
        static_cast<double>(buffers.vertex_positions[i * 3]),
        static_cast<double>(buffers.vertex_positions[i * 3 + 1]),
        static_cast<double>(buffers.vertex_positions[i * 3 + 2]));
  }

  Mesh::FaceCollection faces;
  faces.reserve(index_count / 3);
  for (size_t i = 0; i + 2 < index_count; i += 3) {
    faces.emplace_back(static_cast<Mesh::IndexType>(buffers.indices[i + 0]),
                       static_cast<Mesh::IndexType>(buffers.indices[i + 1]),
                       static_cast<Mesh::IndexType>(buffers.indices[i + 2]));
  }

  return Mesh(std::move(vertices), std::move(faces));
}

}  // namespace intrinsic::geo
