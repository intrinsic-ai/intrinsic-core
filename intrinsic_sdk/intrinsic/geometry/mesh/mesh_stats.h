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

#ifndef INTRINSIC_GEOMETRY_MESH_MESH_STATS_H_
#define INTRINSIC_GEOMETRY_MESH_MESH_STATS_H_

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/api/axis_aligned_bounding_box_3d.h"
#include "intrinsic/marshal/riegeli_coder.h"
#include "riegeli/records/record_reader.h"
#include "riegeli/records/record_writer.h"

namespace intrinsic::geo {

// Summary geometric statistics for a mesh.
struct MeshStats {
  eigenmath::Vector3d vertex_centroid = eigenmath::Vector3d::Zero();
  eigenmath::Vector3d volumetric_centroid = eigenmath::Vector3d::Zero();
  int num_vertices = 0;
  int num_triangles = 0;
  bool closed = true;
  bool contains_primitives = false;
  double volume = 0.0;
  AxisAlignedBoundingBox3d aabb = AxisAlignedBoundingBox3d();
  double min_circumradius = 0.0;
};

}  // namespace intrinsic::geo

namespace intrinsic {

template <>
absl::Status RiegeliCoder<geo::MeshStats>::Encode(
    const geo::MeshStats& value, riegeli::RecordWriterBase& writer);

template <>
absl::StatusOr<geo::MeshStats> RiegeliCoder<geo::MeshStats>::Decode(
    riegeli::RecordReaderBase& reader);

}  // namespace intrinsic

#endif  // INTRINSIC_GEOMETRY_MESH_MESH_STATS_H_
