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

#ifndef INTRINSIC_GEOMETRY_INTERNAL_LEGACY_MESH_IO_LOAD_AI_SCENE_FROM_BUFFER_H_
#define INTRINSIC_GEOMETRY_INTERNAL_LEGACY_MESH_IO_LOAD_AI_SCENE_FROM_BUFFER_H_

#include <memory>

#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "assimp/scene.h"
#include "intrinsic/eigenmath/types.h"

namespace intrinsic::geo {

// Reads an aiScene from the given file content.
//
// File type must be readable by assimp.
absl::StatusOr<std::unique_ptr<aiScene>> LoadAiSceneFromBuffer(
    absl::string_view file_content, absl::string_view extension,
    const eigenmath::Vector3d& scale = eigenmath::Vector3d::Ones());

}  // namespace intrinsic::geo
#endif  // INTRINSIC_GEOMETRY_INTERNAL_LEGACY_MESH_IO_LOAD_AI_SCENE_FROM_BUFFER_H_
