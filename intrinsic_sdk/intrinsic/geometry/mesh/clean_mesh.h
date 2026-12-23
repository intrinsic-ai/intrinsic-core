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

#ifndef INTRINSIC_GEOMETRY_MESH_CLEAN_MESH_H_
#define INTRINSIC_GEOMETRY_MESH_CLEAN_MESH_H_

#include "absl/status/statusor.h"
#include "intrinsic/geometry/mesh/mesh.h"

namespace intrinsic::geo {

// Controls which degenerate faces `CleanMesh` drops.
enum class DegenerateFacePolicy {
  // Keep all faces, including repeated-index and collinear triangles.
  kKeep,
  // Drop only faces that reference the same vertex index more than once.
  kDropRepeatedIndex,
  // Drop repeated-index faces and collinear / near-zero-area triangles.
  kDropCollinear,
};

// Options controlling polygon-soup cleaning in `CleanMesh`.
struct MeshCleaningOptions {
  // Weld exact duplicate vertices (canonicalizing -0.0 to +0.0).
  bool weld_duplicate_vertices = true;
  // Policy for dropping degenerate faces.
  DegenerateFacePolicy degenerate_face_policy =
      DegenerateFacePolicy::kDropCollinear;
  // Drop duplicate faces referencing the same vertices regardless of winding.
  bool drop_duplicate_faces = true;
  // Remove vertices not referenced by any remaining face.
  bool compact_isolated_vertices = true;

  // Welds exact duplicate vertices (canonicalizing -0.0 to +0.0) while
  // preserving all faces and unreferenced vertices.
  static constexpr MeshCleaningOptions WeldOnly() {
    return {
        .weld_duplicate_vertices = true,
        .degenerate_face_policy = DegenerateFacePolicy::kKeep,
        .drop_duplicate_faces = false,
        .compact_isolated_vertices = false,
    };
  }
};

// Validates and cleans a triangle soup `mesh` without CGAL.
//
// Returns `absl::InvalidArgumentError` if `mesh` has non-finite vertices or
// more vertices than `Mesh::IndexType` can address.
absl::StatusOr<Mesh> CleanMesh(const Mesh& mesh,
                               const MeshCleaningOptions& options = {});

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_MESH_CLEAN_MESH_H_
