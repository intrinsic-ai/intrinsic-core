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

#include "intrinsic/geometry/mesh/mesh_stats.h"

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/api/axis_aligned_bounding_box_3d.h"
#include "intrinsic/marshal/riegeli_coder.h"
#include "intrinsic/util/status/status_macros.h"
#include "riegeli/records/record_reader.h"
#include "riegeli/records/record_writer.h"

namespace intrinsic {
namespace {

absl::Status EncodeVector3d(const eigenmath::Vector3d& vector,
                            riegeli::RecordWriterBase& writer) {
  INTR_RETURN_IF_ERROR(RiegeliCoder<double>::Encode(vector.x(), writer));
  INTR_RETURN_IF_ERROR(RiegeliCoder<double>::Encode(vector.y(), writer));
  return RiegeliCoder<double>::Encode(vector.z(), writer);
}

absl::StatusOr<eigenmath::Vector3d> DecodeVector3d(
    riegeli::RecordReaderBase& reader) {
  INTR_ASSIGN_OR_RETURN(const double x, RiegeliCoder<double>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const double y, RiegeliCoder<double>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const double z, RiegeliCoder<double>::Decode(reader));
  return eigenmath::Vector3d(x, y, z);
}

}  // namespace

template <>
absl::Status RiegeliCoder<geo::MeshStats>::Encode(
    const geo::MeshStats& value, riegeli::RecordWriterBase& writer) {
  INTR_RETURN_IF_ERROR(EncodeVector3d(value.vertex_centroid, writer));
  INTR_RETURN_IF_ERROR(EncodeVector3d(value.volumetric_centroid, writer));
  INTR_RETURN_IF_ERROR(RiegeliCoder<int>::Encode(value.num_vertices, writer));
  INTR_RETURN_IF_ERROR(RiegeliCoder<int>::Encode(value.num_triangles, writer));
  INTR_RETURN_IF_ERROR(RiegeliCoder<bool>::Encode(value.closed, writer));
  INTR_RETURN_IF_ERROR(
      RiegeliCoder<bool>::Encode(value.contains_primitives, writer));
  INTR_RETURN_IF_ERROR(RiegeliCoder<double>::Encode(value.volume, writer));
  INTR_RETURN_IF_ERROR(
      RiegeliCoder<geo::AxisAlignedBoundingBox3d>::Encode(value.aabb, writer));
  return RiegeliCoder<double>::Encode(value.min_circumradius, writer);
}

template <>
absl::StatusOr<geo::MeshStats> RiegeliCoder<geo::MeshStats>::Decode(
    riegeli::RecordReaderBase& reader) {
  INTR_ASSIGN_OR_RETURN(const eigenmath::Vector3d vertex_centroid,
                        DecodeVector3d(reader));
  INTR_ASSIGN_OR_RETURN(const eigenmath::Vector3d volumetric_centroid,
                        DecodeVector3d(reader));
  INTR_ASSIGN_OR_RETURN(const int num_vertices,
                        RiegeliCoder<int>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const int num_triangles,
                        RiegeliCoder<int>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const bool closed, RiegeliCoder<bool>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const bool contains_primitives,
                        RiegeliCoder<bool>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const double volume,
                        RiegeliCoder<double>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(
      const geo::AxisAlignedBoundingBox3d aabb,
      RiegeliCoder<geo::AxisAlignedBoundingBox3d>::Decode(reader));
  INTR_ASSIGN_OR_RETURN(const double min_circumradius,
                        RiegeliCoder<double>::Decode(reader));
  return geo::MeshStats{
      .vertex_centroid = vertex_centroid,
      .volumetric_centroid = volumetric_centroid,
      .num_vertices = num_vertices,
      .num_triangles = num_triangles,
      .closed = closed,
      .contains_primitives = contains_primitives,
      .volume = volume,
      .aabb = aabb,
      .min_circumradius = min_circumradius,
  };
}

}  // namespace intrinsic
