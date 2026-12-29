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

#include "intrinsic/geometry/tools/geotk/coacd_command.h"

#include <CLI/CLI.hpp>
#include <cstddef>
#include <memory>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_format.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/convex/compute_coacd.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/tools/geotk/process_io.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

struct CoacdCommandOptions {
  CommonIoOptions io;
  CoacdOptions coacd_options;
};

// Loads `opts.io.exact_ref`, decomposes it into approximate convex hulls with
// `ComputeCoacd`, saves every hull to `opts.io.output_path`, and writes the
// hull count and saved refs to `stdout`.
//
// Invalid options and an input that yields no hulls (for example an empty or
// degenerate mesh) fail before the output store is opened, so they leave no
// output behind. The input is opened read-only, and the output may be the same
// path as the input.
absl::Status RunCoacd(const CoacdCommandOptions& opts) {
  INTR_RETURN_IF_ERROR(ValidateCoacdOptions(opts.coacd_options));
  INTR_ASSIGN_OR_RETURN(
      const Geometry input,
      LoadInputGeometry(opts.io.input_path,
                        {.exact_geometry_ref = opts.io.exact_ref}));
  INTR_ASSIGN_OR_RETURN(const std::vector<Geometry> hulls,
                        ComputeCoacd(input, opts.coacd_options));
  if (hulls.empty()) {
    return absl::InvalidArgumentError(absl::StrFormat(
        "CoACD generated no hulls for '%s'; is the mesh empty or degenerate?",
        opts.io.exact_ref));
  }

  INTR_ASSIGN_OR_RETURN(
      const std::vector<GeometryStorageRefs> saved_refs,
      SaveOutputs(opts.io.output_path, hulls, opts.io.exact_ref));

  absl::PrintF("hull_count: %zu\n", hulls.size());
  for (size_t i = 0; i < hulls.size(); ++i) {
    INTR_RETURN_IF_ERROR(PrintOutput(saved_refs[i], hulls[i]));
  }
  return absl::OkStatus();
}

}  // namespace

void SetupCoacdCommand(CLI::App& process_cmd) {
  const auto opts = std::make_shared<CoacdCommandOptions>();
  CLI::App* const cmd = process_cmd.add_subcommand(
      "coacd", "Decompose a mesh into approximate convex hulls using CoACD");
  BindCommonIoFlags(*cmd, opts->io);
  cmd->add_option("--threshold", opts->coacd_options.threshold,
                  "CoACD concavity threshold in [0.0, 1.0]")
      ->capture_default_str();
  cmd->add_option(
         "--max_convex_hull", opts->coacd_options.max_convex_hull,
         "Maximum convex hulls to generate (>= 1, or -1 for unlimited)")
      ->capture_default_str();
  cmd->callback([opts]() { ThrowIfError(RunCoacd(*opts)); });
}

}  // namespace intrinsic::geo
