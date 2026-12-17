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

#include "intrinsic/geometry/storage/reserialize_geometry.h"

#include "absl/status/status.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/api/io.h"
#include "intrinsic/geometry/proto/v1/geometry.pb.h"
#include "intrinsic/geometry/proto/v1/transformed_geometry.pb.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using GeometryProto = ::intrinsic_proto::geometry::v1::Geometry;
using TransformedGeometryProto =
    ::intrinsic_proto::geometry::v1::TransformedGeometry;

}  // namespace

absl::Status ReserializeGeometry(GeometryProto& geometry,
                                 const GeometryDeserializer& source,
                                 GeometrySerializer& target) {
  if (geometry.data_case() == GeometryProto::DATA_NOT_SET) {
    return absl::OkStatus();
  }
  if (geometry.inline_geometry_data().exact_geometry().has_primitive_set() &&
      !geometry.inline_geometry_data().has_renderable()) {
    return absl::OkStatus();
  }
  INTR_ASSIGN_OR_RETURN(const Geometry loaded, ToGeometry(geometry, &source));
  INTR_ASSIGN_OR_RETURN(*geometry.mutable_geo_ref(),
                        target.SaveGeometry(loaded, {}));
  return absl::OkStatus();
}

absl::Status ReserializeTransformedGeometry(
    TransformedGeometryProto& transformed_geometry,
    const GeometryDeserializer& source, GeometrySerializer& target) {
  if (!transformed_geometry.has_geometry()) {
    return absl::OkStatus();
  }
  return ReserializeGeometry(*transformed_geometry.mutable_geometry(), source,
                             target);
}

}  // namespace intrinsic::geo
