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

#include "intrinsic/geometry/internal/mesh/concatenate_meshes.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "intrinsic/geometry/internal/mesh/remove_duplicate_vertices_from_mesh.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {

namespace {

// Returns a stable hash for deterministic sorting.
template <class T>
size_t ComputeHash(const std::vector<T>& values) {
  return std::hash<std::string_view>{}(std::string_view(
      reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T)));
}

}  // namespace

absl::StatusOr<Mesh> ConcatenateMeshes(const std::vector<Mesh>& meshes) {
  std::vector<const Mesh*> mesh_references;
  mesh_references.reserve(meshes.size());
  for (const auto& mesh : meshes) {
    mesh_references.push_back(&mesh);
  }

  // Sorts for deterministic order. Returning the same concatenated mesh
  // irrespective of the order of input meshes enables us to use memoized
  // results in other parts of the stack (e.g., octree computation).
  std::ranges::sort(mesh_references,
                    [](const Mesh* lhs, const Mesh* rhs) -> bool {
                      if (lhs->vertex_count() != rhs->vertex_count()) {
                        return lhs->vertex_count() < rhs->vertex_count();
                      }
                      if (lhs->face_count() != rhs->face_count()) {
                        return lhs->face_count() < rhs->face_count();
                      }

                      const size_t hash_a = ComputeHash<>(lhs->vertices());
                      const size_t hash_b = ComputeHash<>(rhs->vertices());
                      if (hash_a != hash_b) {
                        return hash_a < hash_b;
                      }

                      const size_t hash_faces_a = ComputeHash<>(lhs->faces());
                      const size_t hash_faces_b = ComputeHash<>(rhs->faces());
                      // If face hashes are same, then the meshes are identical.
                      return hash_faces_a < hash_faces_b;
                    });

  return ConcatenateMeshes(mesh_references);
}

absl::StatusOr<Mesh> ConcatenateMeshes(const std::vector<const Mesh*>& meshes) {
  for (size_t i = 0; i < meshes.size(); ++i) {
    if (meshes[i] == nullptr) {
      return absl::InvalidArgumentError(
          absl::StrCat("Mesh at index ", i, " is null."));
    }
  }
  Mesh result;
  for (size_t i = 0; i < meshes.size(); ++i) {
    INTR_ASSIGN_OR_RETURN(Mesh deduped, RemoveDuplicateVerticesFromMesh(
                                            *meshes[i], std::nullopt));
    if (i == 0) {
      result = std::move(deduped);
    } else {
      result.Append(deduped);
    }
  }
  return result;
}

}  // namespace intrinsic::geo
