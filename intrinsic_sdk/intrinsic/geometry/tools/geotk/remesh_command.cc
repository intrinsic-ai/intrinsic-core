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

#include "intrinsic/geometry/tools/geotk/remesh_command.h"

#include <CLI/CLI.hpp>
#include <memory>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_format.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/remesh/remesh_mesh.h"
#include "intrinsic/geometry/remesh/remesh_mesh_memoize.h"
#include "intrinsic/geometry/tools/geotk/process_io.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

struct RemeshCommandOptions {
  CommonIoOptions io;
  MeshoptRemeshOptions remesh_options;
};

// Remeshes the mesh at `opts.io.exact_ref` and saves it to
// `opts.io.output_path`, which may be the input path.
absl::Status RunRemesh(const RemeshCommandOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const Geometry input,
      LoadInputGeometry(opts.io.input_path,
                        {.exact_geometry_ref = opts.io.exact_ref}));
  INTR_ASSIGN_OR_RETURN(const Geometry output,
                        RemeshMeshMemoize(input, opts.remesh_options));

  INTR_ASSIGN_OR_RETURN(
      const std::vector<GeometryStorageRefs> saved_refs,
      SaveOutputs(opts.io.output_path, absl::MakeConstSpan(&output, 1),
                  opts.io.exact_ref));

  return PrintOutput(saved_refs.front(), output);
}

}  // namespace

void SetupRemeshCommand(CLI::App& process_cmd) {
  const auto opts = std::make_shared<RemeshCommandOptions>();
  CLI::App* const cmd = process_cmd.add_subcommand(
      "remesh",
      "Voxel-remesh a triangle mesh into a watertight manifold using "
      "meshoptimizer");
  BindCommonIoFlags(*cmd, opts->io);
  cmd->add_option(
         "--resolution", opts->remesh_options.resolution,
         absl::StrFormat("Internal voxel grid dimension in [%d, %d]",
                         kMinVoxelRemeshResolution, kMaxVoxelRemeshResolution))
      ->capture_default_str();
  cmd->add_flag(
         "--solve,!--no-solve", opts->remesh_options.solve,
         "Compute optimal vertex positions approximating the original surface")
      ->capture_default_str();
  cmd->add_flag("--shell", opts->remesh_options.shell,
                "Produce a two-sided shell around surfaces instead of filling "
                "closed interiors")
      ->capture_default_str();
  cmd->callback([opts]() { ThrowIfError(RunRemesh(*opts)); });
}

}  // namespace intrinsic::geo
