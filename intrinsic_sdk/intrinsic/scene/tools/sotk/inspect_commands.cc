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

// Copyright 2026 Intrinsic Innovation LLC. All rights reserved.

#include "intrinsic/scene/tools/sotk/inspect_commands.h"

#include <CLI/CLI.hpp>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/scene_object/entity_type_label.h"
#include "intrinsic/scene/scene_object/scene_object_pretty_printer.h"
#include "intrinsic/scene/scene_object/scene_object_view.h"
#include "intrinsic/scene/tools/sotk/sotk_io.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::scene_object {
namespace {

using ::intrinsic::Pose3d;
using ::intrinsic::eigenmath::Quaterniond;
using ::intrinsic::eigenmath::Vector3d;
using ::intrinsic_proto::scene_object::v1::Entity;
using ::intrinsic_proto::scene_object::v1::SceneObject;

using RootPoseMap = absl::flat_hash_map<absl::string_view, Pose3d>;

struct PrintOptions {
  std::string input_path;
  std::vector<std::string> fds_paths;
};

struct PosesOptions {
  std::string input_path;
  std::string entity_name;
  std::vector<std::string> fds_paths;
};

// Loads `opts.input_path` and writes its pretty-printed entity tree to
// `stdout`.
absl::Status RunPrint(const PrintOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const std::optional<google::protobuf::FileDescriptorSet> fds,
      LoadFileDescriptorSets(opts.fds_paths));
  INTR_ASSIGN_OR_RETURN(
      const SceneObject scene_object,
      LoadSceneObject(opts.input_path, fds.has_value() ? &*fds : nullptr));
  absl::PrintF("%s", PrettyPrintSceneObject(scene_object));
  return absl::OkStatus();
}

// Loads `opts.input_path` and writes entity poses in the root entity frame in
// deterministic tree order to `stdout`, optionally filtered to
// `opts.entity_name`.
absl::Status RunPoses(const PosesOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const std::optional<google::protobuf::FileDescriptorSet> fds,
      LoadFileDescriptorSets(opts.fds_paths));
  INTR_ASSIGN_OR_RETURN(
      SceneObject movable_object,
      LoadSceneObject(opts.input_path, fds.has_value() ? &*fds : nullptr));
  INTR_ASSIGN_OR_RETURN(const SceneObjectView view,
                        SceneObjectView::Create(std::move(movable_object)));
  if (!opts.entity_name.empty() &&
      view.FindEntity(opts.entity_name) == nullptr) {
    return absl::NotFoundError(
        absl::StrCat("Unknown entity '", opts.entity_name, "'"));
  }
  INTR_ASSIGN_OR_RETURN(const RootPoseMap root_poses, view.GetRootPoses());
  for (const Entity* const entity :
       view.FilterEntities([&opts](const Entity& entity) {
         return opts.entity_name.empty() || entity.name() == opts.entity_name;
       })) {
    if (const auto pose_it = root_poses.find(entity->name());
        pose_it != root_poses.end()) {
      const Vector3d& translation = pose_it->second.translation();
      const Quaterniond& quaternion = pose_it->second.quaternion();
      absl::PrintF(
          "%s \"%s\" root_t_this: (t: %.5g %.5g %.5g | o: %.5g %.5g %.5g "
          "%.5g)\n",
          EntityTypeLabel(*entity), entity->name(), translation.x(),
          translation.y(), translation.z(), quaternion.x(), quaternion.y(),
          quaternion.z(), quaternion.w());
    }
  }
  return absl::OkStatus();
}

}  // namespace

void SetupInspectCommands(CLI::App& app) {
  CLI::App* const inspect_cmd = app.add_subcommand(
      "inspect", "Inspect SceneObject structure and entity poses");
  inspect_cmd->require_subcommand(1);

  const auto print_opts = std::make_shared<PrintOptions>(PrintOptions());
  CLI::App* const print_cmd = inspect_cmd->add_subcommand(
      "print", "Pretty-print the SceneObject entity tree");
  print_cmd
      ->add_option("-i,--input", print_opts->input_path,
                   "Input SceneObject bundle directory or .pbtxt file")
      ->required();
  AddFileDescriptorSetOption(*print_cmd, print_opts->fds_paths);
  print_cmd->callback([print_opts]() { ThrowIfError(RunPrint(*print_opts)); });

  const auto poses_opts = std::make_shared<PosesOptions>(PosesOptions());
  CLI::App* const poses_cmd = inspect_cmd->add_subcommand(
      "poses", "Print entity poses in the root entity frame");
  poses_cmd
      ->add_option("-i,--input", poses_opts->input_path,
                   "Input SceneObject bundle directory or .pbtxt file")
      ->required();
  poses_cmd->add_option("-e,--entity", poses_opts->entity_name,
                        "Optional entity name filter");
  AddFileDescriptorSetOption(*poses_cmd, poses_opts->fds_paths);
  poses_cmd->callback([poses_opts]() { ThrowIfError(RunPoses(*poses_opts)); });
}

}  // namespace intrinsic::scene_object
