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

#ifndef INTRINSIC_GEOMETRY_INTERNAL_COACD_COACD_MESH_CONVERSION_H_
#define INTRINSIC_GEOMETRY_INTERNAL_COACD_COACD_MESH_CONVERSION_H_

#include "absl/status/statusor.h"
#include "coacd.h"
#include "intrinsic/geometry/internal/mesh/mesh.h"

namespace intrinsic::geo {

// Returns a `coacd::Mesh` converted from `mesh` after welding exact duplicate
// vertices, dropping degenerate/duplicate faces, and compacting isolated
// vertices. Returns `absl::InvalidArgumentError` on invalid input, face counts
// exceeding CoACD's `int` limits, or bounding boxes that overflow `double`.
absl::StatusOr<coacd::Mesh> CleanAndConvertToCoacdMesh(const Mesh& mesh);

// Returns a `Mesh` converted from `coacd_mesh`. Returns `absl::InternalError`
// if the mesh has non-finite vertices or out-of-bounds face indices.
absl::StatusOr<Mesh> FromCoacdMesh(const coacd::Mesh& coacd_mesh);

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_INTERNAL_COACD_COACD_MESH_CONVERSION_H_
