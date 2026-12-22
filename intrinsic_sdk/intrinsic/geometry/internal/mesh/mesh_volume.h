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

// Closedness and volume/centroid helpers for `Mesh`.

#ifndef INTRINSIC_GEOMETRY_INTERNAL_MESH_MESH_VOLUME_H_
#define INTRINSIC_GEOMETRY_INTERNAL_MESH_MESH_VOLUME_H_

#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/mesh/mesh.h"

namespace intrinsic::geo {

// Signed volume and volumetric centroid enclosed by a mesh.
struct MeshVolumeProperties {
  // Signed enclosed volume (positive for outward-oriented faces).
  double signed_volume = 0.0;
  // Center of mass assuming uniform density within the enclosed volume.
  eigenmath::Vector3d volumetric_centroid = eigenmath::Vector3d::Zero();
};

// Returns true if `mesh` is non-empty, closed, and a consistently oriented
// edge-manifold (pinch vertices touching at a single vertex are allowed).
// Returns `absl::InvalidArgumentError` if `mesh` has non-finite vertices.
absl::StatusOr<bool> IsClosedMesh(const Mesh& mesh);

// Returns the signed volume and volumetric centroid of a valid `mesh`, or zero
// properties if `mesh` is empty or has near-zero volume.
absl::StatusOr<MeshVolumeProperties> ComputeMeshVolumeProperties(
    const Mesh& mesh);

// Returns the signed volume of a valid `mesh`, or zero if `mesh` is empty or
// has near-zero volume.
absl::StatusOr<double> ComputeSignedMeshVolume(const Mesh& mesh);

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_INTERNAL_MESH_MESH_VOLUME_H_
