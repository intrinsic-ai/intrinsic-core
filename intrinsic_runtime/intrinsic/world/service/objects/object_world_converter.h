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

#ifndef INTRINSIC_WORLD_SERVICE_OBJECTS_OBJECT_WORLD_CONVERTER_H_
#define INTRINSIC_WORLD_SERVICE_OBJECTS_OBJECT_WORLD_CONVERTER_H_

#include "absl/base/thread_annotations.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/world/objects/object_entity_filter.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"
#include "intrinsic/world/proto/object_world_service.pb.h"
#include "intrinsic/world/service/world_mutex.h"

namespace intrinsic {
namespace object_world {

// Converts the given WorldAndMutex to its proto representation.
absl::StatusOr<intrinsic_proto::world::WorldMetadata> ToProto(
    const WorldAndMutex& world, absl::string_view world_id)
    ABSL_LOCKS_EXCLUDED(world.mtx);

// Converts the given WorldAndMutex to its proto representation. A shared lock
// on 'world.mtx' must be held by the caller.
absl::StatusOr<intrinsic_proto::world::WorldMetadata> ToProtoLocked(
    const WorldAndMutex& world, absl::string_view world_id)
    ABSL_SHARED_LOCKS_REQUIRED(world.mtx);

world::ObjectEntityFilter FromProto(
    const ::intrinsic_proto::world::ObjectEntityFilter& entity_filter);

}  // namespace object_world
}  // namespace intrinsic

#endif  // INTRINSIC_WORLD_SERVICE_OBJECTS_OBJECT_WORLD_CONVERTER_H_
