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

#ifndef INTRINSIC_GEOMETRY_MESH_SIMPLIFICATION_MESHOPT_BUFFERS_H_
#define INTRINSIC_GEOMETRY_MESH_SIMPLIFICATION_MESHOPT_BUFFERS_H_

#include <cstdint>
#include <vector>

#include "absl/status/statusor.h"
#include "intrinsic/geometry/mesh/mesh.h"

namespace intrinsic::geo {

// Flat single-precision vertex and 32-bit triangle index buffers used by
// meshoptimizer.
struct MeshoptBuffers {
  std::vector<float> vertex_positions;
  std::vector<uint32_t> indices;
};

// Converts a Mesh to flat float vertex coordinates [x0, y0, z0, ...] and
// uint32_t triangle indices for meshoptimizer.
//
// Returns kInvalidArgument if any vertex coordinate is non-finite or outside
// the finite float range, since these cannot be represented safely in the
// meshoptimizer buffers.
absl::StatusOr<MeshoptBuffers> ToMeshoptBuffers(const Mesh& mesh);

// Converts flat float vertex coordinates and uint32_t triangle indices from
// meshoptimizer back to a double-precision Mesh. Returns kInvalidArgument if
// any vertex has non-finite coordinates or any face references a vertex index
// outside [0, vertex_count).
absl::StatusOr<Mesh> FromMeshoptBuffers(const MeshoptBuffers& buffers);

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_MESH_SIMPLIFICATION_MESHOPT_BUFFERS_H_
