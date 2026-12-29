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

#include "intrinsic/geometry/tools/geotk/simplify_command.h"

#include <CLI/CLI.hpp>
#include <memory>
#include <vector>

#include "absl/status/status.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/api/simplify_mesh_strict_memoize.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/tools/geotk/process_io.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

struct SimplifyOptions {
  CommonIoOptions io;
  double max_hausdorff_distance = 0.0;
};

// Loads `opts.io.exact_ref` from `opts.io.input_path`, simplifies its mesh with
// SimplifyMeshStrictMemoize, as the geometry processing pipeline does, saves
// the result to `opts.io.output_path`, and writes the saved ref to `stdout`.
//
// The input is opened read-only, so a missing input fails without creating a
// store. The output may be the same path as the input.
absl::Status RunSimplify(const SimplifyOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const Geometry input,
      LoadInputGeometry(opts.io.input_path,
                        {.exact_geometry_ref = opts.io.exact_ref}));
  INTR_ASSIGN_OR_RETURN(
      const Geometry output,
      SimplifyMeshStrictMemoize(input, opts.max_hausdorff_distance));

  INTR_ASSIGN_OR_RETURN(
      const std::vector<GeometryStorageRefs> saved_refs,
      SaveOutputs(opts.io.output_path, absl::MakeConstSpan(&output, 1),
                  opts.io.exact_ref));

  return PrintOutput(saved_refs.front(), output);
}

}  // namespace

void SetupSimplifyCommand(CLI::App& process_cmd) {
  const auto opts = std::make_shared<SimplifyOptions>();
  CLI::App* const cmd = process_cmd.add_subcommand(
      "simplify",
      "Simplify a mesh, keeping every point of the original within "
      "--max_hausdorff_distance of the result");
  BindCommonIoFlags(*cmd, opts->io);
  cmd->add_option("--max_hausdorff_distance", opts->max_hausdorff_distance,
                  "Maximum distance (meters) from the original mesh to the "
                  "simplified one (>= 0)")
      ->required();
  cmd->callback([opts]() { ThrowIfError(RunSimplify(*opts)); });
}

}  // namespace intrinsic::geo
