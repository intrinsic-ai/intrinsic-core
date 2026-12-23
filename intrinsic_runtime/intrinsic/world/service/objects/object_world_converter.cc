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

#include "intrinsic/world/service/objects/object_world_converter.h"

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/object_entity_filter.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"
#include "intrinsic/world/proto/object_world_service.pb.h"
#include "intrinsic/world/service/world_mutex.h"

namespace intrinsic::object_world {

absl::StatusOr<intrinsic_proto::world::WorldMetadata> ToProto(
    const WorldAndMutex& world, absl::string_view world_id) {
  const absl::ReaderMutexLock lock(*world.mtx);
  return ToProtoLocked(world, world_id);
}

absl::StatusOr<intrinsic_proto::world::WorldMetadata> ToProtoLocked(
    const WorldAndMutex& world, absl::string_view world_id) {
  intrinsic_proto::world::WorldMetadata result;
  result.set_id(world_id);
  result.set_world_structure_hash(world.world_structure_hash);
  result.set_user_tag(world.user_tag);
  INTR_RETURN_IF_ERROR(
      FromAbslTime(world.LastUpdate(), result.mutable_last_update()));
  return result;
}

world::ObjectEntityFilter FromProto(
    const ::intrinsic_proto::world::ObjectEntityFilter& entity_filter) {
  return world::ObjectEntityFilter::FromProto(entity_filter);
}

}  // namespace intrinsic::object_world
