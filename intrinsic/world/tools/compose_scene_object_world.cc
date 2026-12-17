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

// Composes a World GZF from SceneObject inputs (GZF or textproto), optional
// SceneObjectConfig textprotos, and optional ObjectWorldUpdates textprotos.

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/flags/flag.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/geometry/storage/gzf_storage.h"
#include "intrinsic/geometry/storage/multi_loader_geometry_library.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/resources/proto/geometric_resource_data.pb.h"
#include "intrinsic/scene/gzfile/gzfile.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/proto/v1/scene_object_config.pb.h"
#include "intrinsic/scene/util/scene_object_gzf.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/component/geometry_component.h"
#include "intrinsic/world/entity_id.h"
#include "intrinsic/world/proto/object_world_updates.pb.h"
#include "intrinsic/world/util/compose_world_util.h"
#include "intrinsic/world/util/kinematic_checks.h"
#include "intrinsic/world/world.h"
#include "ortools/base/helpers.h"
#include "ortools/base/options.h"

ABSL_FLAG(
    std::string, instances_spec, "",
    "Path to a tab-separated spec file where each non-empty line is "
    "<instance_name>\\t<scene_object_gzf_or_pbtxt>\\t<optional_config_pbtxt>.");
ABSL_FLAG(std::vector<std::string>, updates_pbtxts, {},
          "Comma-separated paths to ObjectWorldUpdates textproto files to "
          "apply in order after inserting all scene objects.");
ABSL_FLAG(std::string, output_world_filename, "",
          "Output path for the composed world GZF file.");
ABSL_FLAG(bool, skip_kinematic_checks, false,
          "If set, skips the kinematic sanity checks on the generated world.");

namespace intrinsic {
namespace {

struct InstanceSpec {
  std::string name;
  std::string scene_object_path;
  std::string config_path;
};

absl::StatusOr<std::vector<InstanceSpec>> ParseInstancesSpec(
    absl::string_view spec_path) {
  std::string contents;
  INTR_RETURN_IF_ERROR(
      file::GetContents(spec_path, &contents, file::Defaults()))
      << "Failed to read instances spec file: " << spec_path;

  std::vector<InstanceSpec> specs;
  for (absl::string_view line :
       absl::StrSplit(contents, '\n', absl::SkipEmpty())) {
    std::vector<absl::string_view> fields = absl::StrSplit(line, '\t');
    if (fields.size() < 2 || fields.size() > 3) {
      return absl::InvalidArgumentError(
          absl::StrCat("Malformed instance spec line (expected 2 or 3 "
                       "tab-separated fields): ",
                       line));
    }
    InstanceSpec spec{
        .name = std::string(fields[0]),
        .scene_object_path = std::string(fields[1]),
        .config_path = fields.size() == 3 ? std::string(fields[2]) : "",
    };
    if (spec.name.empty() || spec.scene_object_path.empty()) {
      return absl::InvalidArgumentError(
          absl::StrCat("Instance name and scene_object path must be non-empty "
                       "in line: ",
                       line));
    }
    specs.push_back(std::move(spec));
  }
  return specs;
}

absl::StatusOr<intrinsic_proto::world::ObjectWorldUpdates>
LoadObjectWorldUpdates(absl::Span<const std::string> updates_paths) {
  intrinsic_proto::world::ObjectWorldUpdates all_updates;
  for (const std::string& updates_path : updates_paths) {
    if (updates_path.empty()) {
      continue;
    }
    INTR_ASSIGN_OR_RETURN(
        auto updates,
        file::GetTextProto<intrinsic_proto::world::ObjectWorldUpdates>(
            updates_path, file::Defaults()),
        _ << "Failed to parse ObjectWorldUpdates textproto: " << updates_path);
    all_updates.mutable_updates()->MergeFrom(updates.updates());
  }
  return all_updates;
}

absl::Status DeserializeWorldGeometries(
    World& world, const GeometryLibrary& geometry_library) {
  for (const GeometryEntityId entity_id :
       world.GetTypedEntityIds<GeometryEntityId>()) {
    INTR_ASSIGN_OR_RETURN(
        GeometryComponent * geo_component,
        world.GetComponentByEntityId<GeometryComponent>(entity_id));
    for (const std::string& geo_set_name : geo_component->GetGeometryNames()) {
      INTR_RETURN_IF_ERROR(
          geo_component
              ->GetGeometry(geo_set_name, geometry_library.Deserializer())
              .status());
    }
  }
  return absl::OkStatus();
}

absl::Status MainImpl() {
  const std::string output_world_filename =
      absl::GetFlag(FLAGS_output_world_filename);
  if (output_world_filename.empty()) {
    return absl::InvalidArgumentError("--output_world_filename must be set");
  }

  std::vector<InstanceSpec> specs;
  const std::string instances_spec_path = absl::GetFlag(FLAGS_instances_spec);
  if (!instances_spec_path.empty()) {
    INTR_ASSIGN_OR_RETURN(specs, ParseInstancesSpec(instances_spec_path));
  }

  // Opens each unique GZF once and keeps it alive through World::ToFile().
  absl::flat_hash_map<std::string, std::unique_ptr<GZFile>> open_gzfs;
  std::vector<std::unique_ptr<GeometryLibrary>> gzf_libraries;
  std::vector<intrinsic_proto::resources::GeometricResourceInstanceData>
      instance_data_list;
  instance_data_list.reserve(specs.size());

  for (const InstanceSpec& spec : specs) {
    intrinsic_proto::scene_object::v1::SceneObject scene_object;
    if (absl::EndsWith(spec.scene_object_path, ".gzf")) {
      auto [it, inserted] = open_gzfs.try_emplace(spec.scene_object_path);
      if (inserted) {
        INTR_ASSIGN_OR_RETURN(
            it->second, GZFile::Open(spec.scene_object_path),
            _ << "Failed to open scene object GZF: " << spec.scene_object_path);
        gzf_libraries.push_back(GetReadOnlyGzfGeometryLibrary(*it->second));
      }
      INTR_ASSIGN_OR_RETURN(scene_object,
                            scene_object::GetSceneObjectFromGzf(*it->second),
                            _ << "Failed to extract SceneObject from GZF: "
                              << spec.scene_object_path);
    } else if (absl::EndsWith(spec.scene_object_path, ".pbtxt") ||
               absl::EndsWith(spec.scene_object_path, ".textproto")) {
      INTR_ASSIGN_OR_RETURN(
          scene_object,
          file::GetTextProto<intrinsic_proto::scene_object::v1::SceneObject>(
              spec.scene_object_path, file::Defaults()),
          _ << "Failed to parse SceneObject textproto: "
            << spec.scene_object_path);
    } else {
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported scene object file extension (expected "
                       ".gzf, .pbtxt, or .textproto): ",
                       spec.scene_object_path));
    }

    intrinsic_proto::resources::GeometricResourceInstanceData instance_data;
    instance_data.set_name(spec.name);
    *instance_data.mutable_scene_object() = std::move(scene_object);

    if (!spec.config_path.empty()) {
      INTR_ASSIGN_OR_RETURN(
          *instance_data.mutable_scene_object_config(),
          file::GetTextProto<
              intrinsic_proto::scene_object::v1::SceneObjectConfig>(
              spec.config_path, file::Defaults()),
          _ << "Failed to parse SceneObjectConfig textproto: "
            << spec.config_path);
    }

    instance_data_list.push_back(std::move(instance_data));
  }

  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::world::ObjectWorldUpdates all_updates,
      LoadObjectWorldUpdates(absl::GetFlag(FLAGS_updates_pbtxts)));

  MultiLoaderGeometryLibrary geometry_library(std::move(gzf_libraries));
  INTR_ASSIGN_OR_RETURN(ComposeWorldResult result,
                        ComposeResourceInstancesIntoWorld(
                            instance_data_list, all_updates, geometry_library));

  if (!absl::GetFlag(FLAGS_skip_kinematic_checks)) {
    // Deserializes geometries so collision checks in CheckKinematics() have
    // access to them.
    INTR_RETURN_IF_ERROR(
        DeserializeWorldGeometries(result.world, geometry_library));
    INTR_RETURN_IF_ERROR(CheckKinematics(result.world));
  }

  INTR_ASSIGN_OR_RETURN(std::unique_ptr<GZFile> output_gzf,
                        GZFile::Create(output_world_filename));
  INTR_RETURN_IF_ERROR(
      result.world.ToFile(output_gzf.get(), geometry_library.Deserializer()));
  INTR_RETURN_IF_ERROR(output_gzf->Flush());
  return absl::OkStatus();
}

}  // namespace
}  // namespace intrinsic

int main(int argc, char** argv) {
  InitIntrinsic(argv[0], argc, argv);
  if (const absl::Status status = intrinsic::MainImpl(); !status.ok()) {
    std::cerr << "compose_scene_object_world failed: " << status << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
