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

#ifndef INTRINSIC_GEOMETRY_TOOLS_GEOTK_PROCESS_IO_H_
#define INTRINSIC_GEOMETRY_TOOLS_GEOTK_PROCESS_IO_H_

#include <CLI/CLI.hpp>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/storage/geometry_store.h"

// Input/output helpers shared by the `geotk process` subcommands.

namespace intrinsic::geo {

// Writes `"Error: <message>\n"` to `stderr` and throws
// `CLI::RuntimeError(EXIT_FAILURE)` when `status` is not OK.
void ThrowIfError(const absl::Status& status);

// The `-i,--input`, `-o,--output`, and `--exact_ref` values every `process`
// subcommand takes.
struct CommonIoOptions {
  std::string input_path;
  std::string output_path;
  std::string exact_ref;
};

// Binds required `-i,--input`, `-o,--output`, and `--exact_ref` flags onto
// `cmd`.
void BindCommonIoFlags(CLI::App& cmd, CommonIoOptions& options);

// Writes the saved `refs` (`exact_ref`, and `renderable_ref` if one was saved)
// and, when `output` is a mesh, its size to `stdout`. The simplifiers return
// some inputs unchanged, for example a point cloud when
// `max_hausdorff_distance` is 0, so `output` isn't always a mesh.
absl::Status PrintOutput(
    const intrinsic_proto::geometry::v1::GeometryStorageRefs& refs,
    const Geometry& output);

// Returns the geometry at `refs.exact_geometry_ref` in the store at
// `input_path`, with the renderable at `refs.renderable_ref` if set. The store
// is closed on return, so callers can write back to `input_path`.
absl::StatusOr<Geometry> LoadInputGeometry(absl::string_view input_path,
                                           const GeometryRefSpec& refs);

// Saves `outputs` to a store at `output_path`, flushes it, and returns each
// output's saved refs, in order. `exact_ref` (the input's ref) is only used in
// error messages. No output is saved on error.
absl::StatusOr<std::vector<intrinsic_proto::geometry::v1::GeometryStorageRefs>>
SaveOutputs(absl::string_view output_path, absl::Span<const Geometry> outputs,
            absl::string_view exact_ref);

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_TOOLS_GEOTK_PROCESS_IO_H_
