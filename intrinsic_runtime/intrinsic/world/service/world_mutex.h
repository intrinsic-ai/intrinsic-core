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

#ifndef INTRINSIC_WORLD_SERVICE_WORLD_MUTEX_H_
#define INTRINSIC_WORLD_SERVICE_WORLD_MUTEX_H_

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "absl/base/thread_annotations.h"
#include "absl/log/check.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/platform/pubsub/publisher.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/unique_id.h"
#include "intrinsic/world/objects/object_world.h"
#include "intrinsic/world/world.h"

namespace intrinsic {

// A wrapper holding a World pointer and a mutex that must be held when
// accessing it.
struct WorldAndMutex {
  explicit WorldAndMutex(World world)
      : mtx(std::make_shared<absl::Mutex>()),
        world_structure_hash(intrinsic::WebSafeUuid()),
        last_update(absl::UnixEpoch()),
        world_(std::make_unique<World>(std::move(world))) {}

  explicit WorldAndMutex(World world, std::shared_ptr<absl::Mutex> mtx)
      : mtx(std::move(mtx)),
        world_structure_hash(intrinsic::WebSafeUuid()),
        last_update(absl::UnixEpoch()),
        world_(std::make_unique<World>(std::move(world))) {}

  World* operator->() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    return world_.get();
  }
  const World* operator->() const ABSL_SHARED_LOCKS_REQUIRED(mtx) {
    return world_.get();
  }

  World& operator*() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) { return *world_; }
  const World& operator*() const ABSL_SHARED_LOCKS_REQUIRED(mtx) {
    return *world_;
  }

  World& world() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) { return *world_; }
  const World& world() const ABSL_SHARED_LOCKS_REQUIRED(mtx) { return *world_; }

  // TODO(stoyang): Ideally this should not require a write lock when we already
  // have the view and the user only intends to read from the view.
  absl::StatusOr<std::shared_ptr<object_world::ObjectWorld>> GetObjectWorld()
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    if (object_world == nullptr) {
      INTR_ASSIGN_OR_RETURN(object_world,
                            object_world::ObjectWorld::CreateView(*world_));
    }

    return object_world;
  }

  // We clear the object world when we know that something in the entity world
  // was changed directly and not through the object world. This ensures that
  // the interface of the object world is consistent with the entity world.
  void ClearObjectWorld() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    object_world.reset();
  }

  // Replaces the world with `new_world`, e.g. a staged clone to which a batch
  // of updates was applied successfully. If `new_object_world` is set, it must
  // be a view of `*new_world` and becomes the cached object world, so the next
  // `GetObjectWorld()` does not build a new view. Otherwise the cached object
  // world is cleared and rebuilt on the next `GetObjectWorld()`. The previous
  // `World` is destroyed: any `std::shared_ptr<object_world::ObjectWorld>`
  // previously returned by `GetObjectWorld()` refers to it and must not be used
  // after this call.
  void ReplaceWorld(
      std::unique_ptr<World> new_world,
      std::shared_ptr<object_world::ObjectWorld> new_object_world = nullptr)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    CHECK_NE(new_world, nullptr);
    if (new_object_world != nullptr) {
      CHECK_EQ(&new_object_world->GetEntityWorld(), new_world.get());
    }
    // Assign `object_world` before `world_` so the previous view is released
    // before the previous `World` is destroyed.
    object_world = std::move(new_object_world);
    world_ = std::move(new_world);
  }

  void UpdateStructureHash() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    world_structure_hash = intrinsic::WebSafeUuid();
  }

  // Updates the last update timestamp of the world. The timestamp is guaranteed
  // to be monotonic (i.e., it will not be updated to an earlier time).
  void UpdateTimestamp(absl::Time update_timestamp = absl::Now())
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mtx) {
    last_update = std::max(last_update, update_timestamp);
  }

  absl::Time LastUpdate() const ABSL_SHARED_LOCKS_REQUIRED(mtx) {
    return last_update;
  }

  std::shared_ptr<absl::Mutex> mtx;
  std::string world_structure_hash ABSL_GUARDED_BY(mtx);
  std::string user_tag ABSL_GUARDED_BY(mtx);
  std::unique_ptr<Publisher> publisher ABSL_GUARDED_BY(mtx);

 private:
  absl::Time last_update ABSL_GUARDED_BY(mtx);
  // Declared before `object_world` so that `object_world`, which refers to
  // `*world_`, is destroyed first.
  std::unique_ptr<World> world_ ABSL_GUARDED_BY(mtx);
  std::shared_ptr<object_world::ObjectWorld> object_world ABSL_GUARDED_BY(mtx);
};

}  // namespace intrinsic

#endif  // INTRINSIC_WORLD_SERVICE_WORLD_MUTEX_H_
