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

#include "intrinsic/scene/tools/sotk/edit_commands.h"

#include <CLI/CLI.hpp>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/scene/processing/joint_editing.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/tools/sotk/sotk_io.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/proto/kinematics_component.pb.h"

namespace intrinsic::scene_object {
namespace {

using ::intrinsic::eigenmath::Vector3d;
using ::intrinsic_proto::scene_object::v1::SceneObject;
using ::intrinsic_proto::world::KinematicsComponent;

using SceneObjectTransformFn =
    absl::FunctionRef<absl::StatusOr<SceneObject>(const SceneObject&)>;

struct AddJointOptions {
  std::string input_path;
  std::string output_path;
  std::vector<std::string> fds_paths;
  AddJointParams params;
};

struct UpdateJointOptions {
  std::string input_path;
  std::string output_path;
  std::vector<std::string> fds_paths;
  UpdateJointParams params;
};

struct DeleteJointOptions {
  std::string input_path;
  std::string output_path;
  std::vector<std::string> fds_paths;
  std::string joint_name;
};

// Loads `input_path`, transforms the SceneObject via `transform_fn`, and writes
// the updated SceneObject to `output_path`, resolving `user_data` types with
// `fds_paths`.
absl::Status ApplySceneObjectEdit(absl::string_view input_path,
                                  absl::string_view output_path,
                                  absl::Span<const std::string> fds_paths,
                                  SceneObjectTransformFn transform_fn) {
  INTR_ASSIGN_OR_RETURN(
      const std::optional<google::protobuf::FileDescriptorSet> fds,
      LoadFileDescriptorSets(fds_paths));
  const google::protobuf::FileDescriptorSet* const fds_ptr =
      fds.has_value() ? &*fds : nullptr;
  INTR_ASSIGN_OR_RETURN(const SceneObject loaded,
                        LoadSceneObject(input_path, fds_ptr));
  INTR_ASSIGN_OR_RETURN(const SceneObject updated, transform_fn(loaded));
  return SaveSceneObject(updated, input_path, output_path, fds_ptr);
}

// Adds a joint configured by `opts` between `opts.input_path` and
// `opts.output_path`.
absl::Status RunAddJoint(const AddJointOptions& opts) {
  return ApplySceneObjectEdit(opts.input_path, opts.output_path, opts.fds_paths,
                              [&opts](const SceneObject& scene_object) {
                                return AddJoint(scene_object, opts.params);
                              });
}

// Applies partial joint updates from `opts` between `opts.input_path` and
// `opts.output_path`.
absl::Status RunUpdateJoint(const UpdateJointOptions& opts) {
  return ApplySceneObjectEdit(opts.input_path, opts.output_path, opts.fds_paths,
                              [&opts](const SceneObject& scene_object) {
                                return UpdateJoint(scene_object, opts.params);
                              });
}

// Deletes `opts.joint_name` between `opts.input_path` and `opts.output_path`.
absl::Status RunDeleteJoint(const DeleteJointOptions& opts) {
  return ApplySceneObjectEdit(opts.input_path, opts.output_path, opts.fds_paths,
                              [&opts](const SceneObject& scene_object) {
                                return DeleteJoint(scene_object,
                                                   opts.joint_name);
                              });
}

// Binds required `--input`, `--output`, and `--name` flags onto `sub_cmd`.
void BindJointTargetFlags(CLI::App& sub_cmd, std::string& input_path,
                          std::string& output_path, std::string& joint_name) {
  sub_cmd
      .add_option("-i,--input", input_path,
                  "Input SceneObject bundle directory or .pbtxt file")
      ->required();
  sub_cmd
      .add_option("-o,--output", output_path,
                  "Output SceneObject bundle directory or .pbtxt file")
      ->required();
  sub_cmd.add_option("--name", joint_name, "Joint entity name")->required();
}

// Returns a case-insensitive CLI11 transformer mapping motion-type names to
// `KinematicsComponent::MotionType` enum values.
CLI::CheckedTransformer MakeMotionTypeTransformer() {
  return CLI::CheckedTransformer(
      std::map<std::string, KinematicsComponent::MotionType>{
          {"revolute", KinematicsComponent::MOTION_TYPE_REVOLUTE},
          {"prismatic", KinematicsComponent::MOTION_TYPE_PRISMATIC},
          {"fixed", KinematicsComponent::MOTION_TYPE_FIXED},
      },
      CLI::ignore_case);
}

// Binds `option_name` on `sub_cmd` to parse three `double` coordinates into a
// `Vector3d` or `std::optional<Vector3d>` target.
template <typename VectorTarget>
void BindVector3dOption(CLI::App& sub_cmd, const std::string& option_name,
                        VectorTarget& target, const std::string& description) {
  sub_cmd.add_option_function<std::array<double, 3>>(
      option_name,
      [&target](const std::array<double, 3>& values) {
        target = Vector3d(values[0], values[1], values[2]);
      },
      description);
}

// Binds optional `--origin`, `--axis`, and `--limits` flags onto `sub_cmd`.
template <typename JointParamsType>
void BindJointFrameAndLimitsFlags(CLI::App& sub_cmd, JointParamsType& params) {
  BindVector3dOption(sub_cmd, "--origin", params.origin_root_frame,
                     "Joint origin (x y z) in root frame (meters)");
  BindVector3dOption(sub_cmd, "--axis", params.axis_root_frame,
                     "Joint axis (x y z) in root frame");
  sub_cmd.add_option("--limits", params.limits,
                     "Joint position limits (lower upper)");
}

// Registers `sotk edit add_joint` onto `edit_cmd`, binding flags directly into
// `AddJointParams`.
void SetupAddJointSubcommand(CLI::App& edit_cmd) {
  const auto add_opts = std::make_shared<AddJointOptions>(AddJointOptions());
  CLI::App* const add_cmd =
      edit_cmd.add_subcommand("add_joint", "Add an articulated joint");
  BindJointTargetFlags(*add_cmd, add_opts->input_path, add_opts->output_path,
                       add_opts->params.joint_name);
  add_cmd
      ->add_option("--parent", add_opts->params.parent_link, "Parent link name")
      ->required();
  add_cmd->add_option("--child", add_opts->params.child_link, "Child link name")
      ->required();
  add_cmd
      ->add_option("--type", add_opts->params.motion_type,
                   "Joint motion type (revolute, prismatic, fixed)")
      ->required()
      ->transform(MakeMotionTypeTransformer());
  BindJointFrameAndLimitsFlags(*add_cmd, add_opts->params);
  AddFileDescriptorSetOption(*add_cmd, add_opts->fds_paths);
  add_cmd->callback([add_opts]() { ThrowIfError(RunAddJoint(*add_opts)); });
}

// Registers `sotk edit update_joint` onto `edit_cmd`, binding optional flags
// directly into `UpdateJointParams`.
void SetupUpdateJointSubcommand(CLI::App& edit_cmd) {
  const auto update_opts =
      std::make_shared<UpdateJointOptions>(UpdateJointOptions());
  CLI::App* const update_cmd =
      edit_cmd.add_subcommand("update_joint", "Update an existing joint");
  BindJointTargetFlags(*update_cmd, update_opts->input_path,
                       update_opts->output_path,
                       update_opts->params.joint_name);
  update_cmd->add_option("--parent", update_opts->params.parent_link,
                         "Parent link name");
  update_cmd->add_option("--child", update_opts->params.child_link,
                         "Child link name");
  update_cmd
      ->add_option("--type", update_opts->params.motion_type,
                   "Joint motion type (revolute, prismatic, fixed)")
      ->transform(MakeMotionTypeTransformer());
  BindJointFrameAndLimitsFlags(*update_cmd, update_opts->params);
  AddFileDescriptorSetOption(*update_cmd, update_opts->fds_paths);
  update_cmd->callback(
      [update_opts]() { ThrowIfError(RunUpdateJoint(*update_opts)); });
}

// Registers `sotk edit delete_joint` onto `edit_cmd`.
void SetupDeleteJointSubcommand(CLI::App& edit_cmd) {
  const auto delete_opts =
      std::make_shared<DeleteJointOptions>(DeleteJointOptions());
  CLI::App* const delete_cmd = edit_cmd.add_subcommand(
      "delete_joint", "Delete a joint and reparent its child entities");
  BindJointTargetFlags(*delete_cmd, delete_opts->input_path,
                       delete_opts->output_path, delete_opts->joint_name);
  AddFileDescriptorSetOption(*delete_cmd, delete_opts->fds_paths);
  delete_cmd->callback(
      [delete_opts]() { ThrowIfError(RunDeleteJoint(*delete_opts)); });
}

}  // namespace

void SetupEditCommands(CLI::App& app) {
  CLI::App* const edit_cmd = app.add_subcommand(
      "edit", "Add, update, or delete SceneObject entities and joints");
  edit_cmd->require_subcommand(1);

  SetupAddJointSubcommand(*edit_cmd);
  SetupUpdateJointSubcommand(*edit_cmd);
  SetupDeleteJointSubcommand(*edit_cmd);
}

}  // namespace intrinsic::scene_object
