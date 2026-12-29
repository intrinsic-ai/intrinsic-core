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

#include "intrinsic/geometry/tools/geotk/simplify_visual_command.h"

#include <CLI/CLI.hpp>
#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/api/simplify_preserving_appearance_memoize.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/tools/geotk/process_io.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

struct SimplifyVisualOptions {
  CommonIoOptions io;
  std::string renderable_ref;
  double target_triangle_ratio = 0.5;
};

// Loads `opts.io.exact_ref` (and `opts.renderable_ref`, if set), simplifies it
// with SimplifyPreservingAppearanceMemoize, as the geometry processing
// pipeline's visual simplification step does, saves the result to
// `opts.io.output_path`, and writes the saved refs to `stdout`.
//
// The exact mesh is always simplified and saved. With a renderable ref, the
// user GLB is simplified (keeping textures, UVs, normals, vertex colors and
// materials), saved, and the exact mesh is rebuilt from it. Without one, a GLB
// is generated from the exact mesh only to run the simplification on, and is
// not saved.
absl::Status RunSimplifyVisual(const SimplifyVisualOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const Geometry input,
      LoadInputGeometry(opts.io.input_path,
                        {.exact_geometry_ref = opts.io.exact_ref,
                         .renderable_ref = opts.renderable_ref}));
  INTR_ASSIGN_OR_RETURN(
      const Geometry output,
      SimplifyPreservingAppearanceMemoize(input, opts.target_triangle_ratio));

  INTR_ASSIGN_OR_RETURN(
      const std::vector<GeometryStorageRefs> saved_refs,
      SaveOutputs(opts.io.output_path, absl::MakeConstSpan(&output, 1),
                  opts.io.exact_ref));

  return PrintOutput(saved_refs.front(), output);
}

}  // namespace

void SetupSimplifyVisualCommand(CLI::App& process_cmd) {
  const auto opts = std::make_shared<SimplifyVisualOptions>();
  CLI::App* const cmd = process_cmd.add_subcommand(
      "simplify_visual",
      "Simplify a visual mesh while keeping its textures, UVs, normals, vertex "
      "colors and materials");
  BindCommonIoFlags(*cmd, opts->io);
  cmd->add_option("--renderable_ref", opts->renderable_ref,
                  "Input renderable GLB storage reference. When omitted, only "
                  "the simplified exact mesh is saved");
  cmd->add_option("--target_triangle_ratio", opts->target_triangle_ratio,
                  "Fraction of each primitive's triangles to keep, in (0, 1]")
      ->required();
  cmd->callback([opts]() { ThrowIfError(RunSimplifyVisual(*opts)); });
}

}  // namespace intrinsic::geo
