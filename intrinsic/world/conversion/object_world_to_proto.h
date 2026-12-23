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

#ifndef GOOGLE3_INTRINSIC_WORLD_CONVERSION_OBJECT_WORLD_TO_PROTO_H_
#define GOOGLE3_INTRINSIC_WORLD_CONVERSION_OBJECT_WORLD_TO_PROTO_H_

#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/world/entity_id.h"
#include "intrinsic/world/objects/frame_internal.h"
#include "intrinsic/world/objects/world_object_internal.h"
#include "intrinsic/world/proto/object_world_service.pb.h"

namespace intrinsic {
namespace object_world {

// Converts the internal entity with the given id to its external/public proto
// representation.
absl::StatusOr<intrinsic_proto::world::Entity> ToProto(
    AttachmentEntityId entity_id, absl::string_view world_id,
    const WorldObject& object);

// Converts the given WorldObject to its proto representation. The returned
// Object message including Frame messages nested within is populated according
// to the given ObjectView.
absl::StatusOr<intrinsic_proto::world::Object> ToProto(
    const WorldObject& object, absl::string_view world_id,
    intrinsic_proto::world::ObjectView view);

// Converts the given vector of WorldObjects to their Objects proto
// representation.
absl::StatusOr<intrinsic_proto::world::Objects> ToProto(
    const std::vector<const WorldObject*>& objects, absl::string_view world_id,
    intrinsic_proto::world::ObjectView view);

// Converts the given Frame to its proto representation. Returns a fully
// populated Frame message.
// Note that there is no "FrameView" parameter. Frame messages are only
// populated partially when inlined into an Object message (see ToProto(const
// WorldObject&, ...) above).
absl::StatusOr<intrinsic_proto::world::Frame> ToProto(
    const Frame& frame, absl::string_view world_id);

}  // namespace object_world
}  // namespace intrinsic

#endif  // GOOGLE3_INTRINSIC_WORLD_CONVERSION_OBJECT_WORLD_TO_PROTO_H_
