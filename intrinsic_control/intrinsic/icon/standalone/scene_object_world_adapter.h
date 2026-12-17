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

#ifndef INTRINSIC_ICON_STANDALONE_SCENE_OBJECT_WORLD_ADAPTER_H_
#define INTRINSIC_ICON_STANDALONE_SCENE_OBJECT_WORLD_ADAPTER_H_

#include <memory>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/world/proto/object_world_service.grpc.pb.h"
#include "intrinsic/world/service/object_world_service.h"
#include "intrinsic/world/service/world_storage.h"
#include "intrinsic/world/world.h"

namespace intrinsic::icon {

// Default world ID matching Intrinsic's standard belief world ID (used across
// ICON `world_service_from_grpc` configs).
inline constexpr absl::string_view kDefaultWorldId = "world";

// Loads a composed `World` from a `.gzf` file (for example, produced by the
// `scene_object_world` Bazel rule). Returns `INVALID_ARGUMENT` if `gzf_path`
// is empty, or propagates errors from `GZFile::Open` and `World::FromFile`.
absl::StatusOr<World> LoadWorldFromGzf(absl::string_view gzf_path);

// Owns an in-memory `WorldStorage` and an initialized `ObjectWorldService`
// serving a pre-populated world over gRPC without Kubernetes or a geometry
// storage server.
class SceneObjectWorldAdapter {
 public:
  // Creates an adapter backed by `world` registered under `world_id` (defaults
  // to `kDefaultWorldId`). Returns `INVALID_ARGUMENT` if `world_id` is empty,
  // or propagates errors from `ObjectWorld::VerifyWorldIsCompatible` if
  // `world` is incompatible.
  static absl::StatusOr<std::unique_ptr<SceneObjectWorldAdapter>> Create(
      World world, absl::string_view world_id = kDefaultWorldId);

  ~SceneObjectWorldAdapter();

  SceneObjectWorldAdapter(const SceneObjectWorldAdapter&) = delete;
  SceneObjectWorldAdapter& operator=(const SceneObjectWorldAdapter&) = delete;

  // Returns a non-owning pointer to the gRPC service for
  // `grpc::ServerBuilder::RegisterService(...)`. This
  // `SceneObjectWorldAdapter` must outlive any `grpc::Server` it is
  // registered with (shut down the server first).
  intrinsic_proto::world::ObjectWorldService::Service* service() {
    return service_.get();
  }

 private:
  SceneObjectWorldAdapter(
      std::unique_ptr<WorldStorage> world_storage,
      std::unique_ptr<object_world::ObjectWorldService> service);

  // `service_` holds a reference to `*world_storage_` and clears its callbacks
  // on destruction, so `world_storage_` must be declared first to outlive it.
  std::unique_ptr<WorldStorage> world_storage_;
  std::unique_ptr<object_world::ObjectWorldService> service_;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_STANDALONE_SCENE_OBJECT_WORLD_ADAPTER_H_
