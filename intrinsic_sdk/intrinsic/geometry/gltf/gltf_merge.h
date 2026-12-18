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

#ifndef INTRINSIC_GEOMETRY_GLTF_GLTF_MERGE_H_
#define INTRINSIC_GEOMETRY_GLTF_GLTF_MERGE_H_

#include "absl/status/status.h"
#include "tiny_gltf.h"

namespace intrinsic::geo {

// Merges `sub_model` into `main_model` and attaches its scene hierarchy
// under `main_model.nodes[target_node_idx]`.
//
// When `sub_model` is a single trivial mesh and
// `main_model.nodes[target_node_idx]` has no mesh, assigns the mesh
// directly to that node.
//
// Returns `InvalidArgumentError` on aliasing (`&sub_model == &main_model`) or
// out-of-range `target_node_idx` without mutating `main_model`.
absl::Status MergeGltfModel(tinygltf::Model& main_model,
                            const tinygltf::Model& sub_model,
                            int target_node_idx);

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_GLTF_GLTF_MERGE_H_
