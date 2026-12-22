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

#include "intrinsic/geometry/internal/mesh/io/ai_scene_to_mesh.h"

#include <cmath>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "assimp/mesh.h"
#include "assimp/scene.h"
#include "assimp/vector3.h"
#include "intrinsic/geometry/internal/mesh/concatenate_meshes.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {

absl::StatusOr<Mesh> AiSceneToMesh(const aiScene& scene) {
  if (scene.mRootNode == nullptr) {
    return absl::InvalidArgumentError("Input scene has no root node!");
  }

  if (!scene.mRootNode->mTransformation.IsIdentity()) {
    return absl::InvalidArgumentError(
        "We do not support transformations on the scene. b/180961517");
  }

  std::vector<Mesh> meshes;
  for (const aiMesh* ai_scene_mesh :
       absl::MakeConstSpan(scene.mMeshes, scene.mNumMeshes)) {
    Mesh::VertexCollection vertices;
    vertices.reserve(ai_scene_mesh->mNumVertices);
    // Add new rows to the vertex matrix and fill them in.
    for (const aiVector3D& vertex : absl::MakeConstSpan(
             ai_scene_mesh->mVertices, ai_scene_mesh->mNumVertices)) {
      if (!(std::isfinite(vertex.x) && std::isfinite(vertex.y) &&
            std::isfinite(vertex.z))) {
        return absl::InvalidArgumentError("Mesh contains invalid vertices.");
      }
      vertices.emplace_back(vertex.x, vertex.y, vertex.z);
    }

    Mesh::FaceCollection faces;
    faces.reserve(ai_scene_mesh->mNumFaces);
    // Add new rows to the face matrix and fill them in.
    for (const aiFace& face :
         absl::MakeConstSpan(ai_scene_mesh->mFaces, ai_scene_mesh->mNumFaces)) {
      if (face.mNumIndices != 3) {
        return absl::InternalError("Unsupported number of vertices in a face");
      }
      const absl::Span<const unsigned int> indices =
          absl::MakeConstSpan(face.mIndices, face.mNumIndices);
      faces.emplace_back(indices[0], indices[1], indices[2]);
    }
    INTR_ASSIGN_OR_RETURN(Mesh mesh,
                          Mesh::Create(std::move(vertices), std::move(faces)));
    meshes.push_back(std::move(mesh));
  }

  return ConcatenateMeshes(meshes);
}

}  // namespace intrinsic::geo
