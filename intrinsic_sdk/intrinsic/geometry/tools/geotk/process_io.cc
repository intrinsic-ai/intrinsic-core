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

#include "intrinsic/geometry/tools/geotk/process_io.h"

#include <CLI/CLI.hpp>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "absl/cleanup/cleanup.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/geometry/api/exact_geometry.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/mesh/mesh.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/storage/geometry_store.h"
#include "intrinsic/util/object_store/object_ref.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

void ThrowIfError(const absl::Status& status) {
  if (!status.ok()) {
    absl::FPrintF(stderr, "Error: %s\n", status.message());
    throw CLI::RuntimeError(EXIT_FAILURE);
  }
}

void BindCommonIoFlags(CLI::App& cmd, CommonIoOptions& options) {
  cmd.add_option("-i,--input", options.input_path,
                 "Input geometry storage directory or .gzf")
      ->required();
  cmd.add_option("-o,--output", options.output_path,
                 "Output geometry storage directory or .gzf")
      ->required();
  cmd.add_option("--exact_ref", options.exact_ref,
                 "Input exact geometry storage reference")
      ->required();
}

absl::Status PrintOutput(const GeometryStorageRefs& refs,
                         const Geometry& output) {
  absl::PrintF("exact_ref: %s\n", refs.exact_geometry_ref());
  if (!refs.renderable_ref().empty()) {
    absl::PrintF("renderable_ref: %s\n", refs.renderable_ref());
  }
  if (!output.GetExactGeometry().HasMesh()) {
    return absl::OkStatus();
  }
  INTR_ASSIGN_OR_RETURN(const ObjectRef<Mesh> mesh,
                        output.GetExactGeometry().GetMesh());
  absl::PrintF("mesh: %zu vertices, %zu faces\n", mesh.Value().vertex_count(),
               mesh.Value().face_count());
  return absl::OkStatus();
}

absl::StatusOr<Geometry> LoadInputGeometry(absl::string_view input_path,
                                           const GeometryRefSpec& refs) {
  INTR_ASSIGN_OR_RETURN(
      const GeometryStore in_store,
      GeometryStore::Open(input_path, GeometryStore::OpenMode::kReadOnly));
  INTR_ASSIGN_OR_RETURN(Geometry geometry,
                        in_store.Load(MakeGeometryStorageRefs(refs)));
  if (!refs.renderable_ref.empty() && geometry.GetRenderable() == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Renderable ref '%s' not found in '%s'",
                        refs.renderable_ref, input_path));
  }
  return geometry;
}

absl::StatusOr<std::vector<GeometryStorageRefs>> SaveOutputs(
    absl::string_view output_path, absl::Span<const Geometry> outputs,
    absl::string_view exact_ref) {
  INTR_ASSIGN_OR_RETURN(GeometryStore out_store,
                        GeometryStore::Open(output_path));
  absl::Cleanup discard_on_error = [&out_store] { out_store.Discard(); };
  std::vector<GeometryStorageRefs> saved_refs;
  saved_refs.reserve(outputs.size());
  for (size_t i = 0; i < outputs.size(); ++i) {
    INTR_ASSIGN_OR_RETURN(GeometryStorageRefs refs, out_store.Save(outputs[i]),
                          _ << " (saving output " << i << " of "
                            << outputs.size() << " for exact_ref '" << exact_ref
                            << "')");
    saved_refs.push_back(std::move(refs));
  }
  INTR_RETURN_IF_ERROR(out_store.Flush());
  std::move(discard_on_error).Cancel();
  return saved_refs;
}

}  // namespace intrinsic::geo
