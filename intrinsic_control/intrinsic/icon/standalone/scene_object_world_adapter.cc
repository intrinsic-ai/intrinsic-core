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

#include "intrinsic/icon/standalone/scene_object_world_adapter.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "grpcpp/server_context.h"
#include "intrinsic/geometry/storage/dummy_storage.h"
#include "intrinsic/scene/gzfile/gzfile.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/object_world.h"
#include "intrinsic/world/service/object_world_service.h"
#include "intrinsic/world/service/world_storage.h"
#include "intrinsic/world/world.h"

namespace intrinsic::icon {

absl::StatusOr<World> LoadWorldFromGzf(const absl::string_view gzf_path) {
  if (gzf_path.empty()) {
    return absl::InvalidArgumentError("gzf_path must not be empty.");
  }
  INTR_ASSIGN_OR_RETURN(const std::unique_ptr<GZFile> gz_file,
                        GZFile::Open(gzf_path));
  return World::FromFile(*gz_file);
}

SceneObjectWorldAdapter::SceneObjectWorldAdapter(
    std::unique_ptr<WorldStorage> world_storage,
    std::unique_ptr<object_world::ObjectWorldService> service)
    : world_storage_(std::move(world_storage)), service_(std::move(service)) {}

SceneObjectWorldAdapter::~SceneObjectWorldAdapter() = default;

absl::StatusOr<std::unique_ptr<SceneObjectWorldAdapter>>
SceneObjectWorldAdapter::Create(World world, const absl::string_view world_id) {
  if (world_id.empty()) {
    return absl::InvalidArgumentError("world_id must not be empty.");
  }
  INTR_RETURN_IF_ERROR(
      object_world::ObjectWorld::VerifyWorldIsCompatible(world));
  std::vector<WorldStorage::InitWorld> init_worlds;
  init_worlds.push_back(
      {.world_id = std::string(world_id), .world = std::move(world)});

  INTR_ASSIGN_OR_RETURN(std::unique_ptr<WorldStorage> world_storage,
                        WorldStorage::Create(std::move(init_worlds)));
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<object_world::ObjectWorldService> service,
      object_world::ObjectWorldService::CreateService(
          *world_storage,
          // `ObjectWorldService` currently only uses geometry for mutations,
          // footprint checks, and composition, not ICON's startup reads; ICON
          // loads collision meshes from `GeometryService`, so replace this and
          // serve `GeometryService` together if self-collision is added later.
          [](grpc::ServerContext*) { return GetDummyGeometryLibrary(); }));
  service->Init(/*disable_asset_frame_edits=*/true);

  return absl::WrapUnique(new SceneObjectWorldAdapter(std::move(world_storage),
                                                      std::move(service)));
}

}  // namespace intrinsic::icon
