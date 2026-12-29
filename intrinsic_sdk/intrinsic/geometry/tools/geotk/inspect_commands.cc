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

#include "intrinsic/geometry/tools/geotk/inspect_commands.h"

#include <CLI/CLI.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/geometry/api/axis_aligned_bounding_box_3d.h"
#include "intrinsic/geometry/api/compute_axis_aligned_bounding_box_3d.h"
#include "intrinsic/geometry/api/exact_geometry.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/api/renderable.h"
#include "intrinsic/geometry/mesh/compute_mesh_stats.h"
#include "intrinsic/geometry/mesh/mesh_stats.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/shapes/point_cloud.h"
#include "intrinsic/geometry/storage/geometry_store.h"
#include "intrinsic/util/object_store/object_ref.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

// Writes `"Error: <message>\n"` to `stderr` and throws
// `CLI::RuntimeError(EXIT_FAILURE)` when `status` is not OK.
void ThrowIfError(const absl::Status& status) {
  if (!status.ok()) {
    absl::FPrintF(stderr, "Error: %s\n", status.message());
    throw CLI::RuntimeError(EXIT_FAILURE);
  }
}

struct InspectOptions {
  std::string input_path;
  std::string exact_ref;
  std::string renderable_ref;
};

enum class GeometryKind : uint8_t {
  kEmpty,
  kMesh,
  kPrimitives,
  kPointCloud,
};

// Returns the name printed for `kind` in the `kind:` line.
absl::string_view GeometryKindName(GeometryKind kind) {
  switch (kind) {
    case GeometryKind::kEmpty:
      return "empty";
    case GeometryKind::kMesh:
      return "mesh";
    case GeometryKind::kPrimitives:
      return "primitives";
    case GeometryKind::kPointCloud:
      return "point_cloud";
  }
  return "unknown";
}

struct GeometrySummary {
  size_t primitive_count = 0;
  // Set when the geometry has a non-empty mesh or primitive shapes.
  std::optional<MeshStats> mesh_stats;
  size_t point_count = 0;
  // Unset when the geometry has no vertices or points.
  std::optional<AxisAlignedBoundingBox3d> bounds;
  // Unset when the geometry has no renderable GLB.
  std::optional<size_t> renderable_bytes;
  GeometryKind kind = GeometryKind::kEmpty;
  bool has_normals = false;
};

// Populates `summary.mesh_stats`, `summary.bounds`, and (unless already
// classified as primitives) `summary.kind` from `geometry`'s mesh.
absl::Status PopulateMeshSummary(const Geometry& geometry,
                                 GeometrySummary& summary) {
  INTR_ASSIGN_OR_RETURN(const MeshStats stats, ComputeMeshStats(geometry));
  if (summary.kind == GeometryKind::kPrimitives) {
    summary.mesh_stats = stats;
  } else if (stats.num_vertices > 0 || stats.num_triangles > 0) {
    summary.kind = GeometryKind::kMesh;
    summary.mesh_stats = stats;
  }
  if (!stats.aabb.IsEmpty()) {
    summary.bounds = stats.aabb;
  }
  return absl::OkStatus();
}

// Populates `summary` for a point-cloud `geometry`.
absl::Status PopulatePointCloudSummary(const Geometry& geometry,
                                       GeometrySummary& summary) {
  INTR_ASSIGN_OR_RETURN(const ObjectRef<PointCloud> cloud_ref,
                        geometry.GetExactGeometry().GetPointCloud());
  const PointCloud& cloud = cloud_ref.Value();
  summary.kind = GeometryKind::kPointCloud;
  summary.point_count = cloud.getPoints().size();
  summary.has_normals = !cloud.getPoints().empty() && cloud.hasNormals();
  INTR_ASSIGN_OR_RETURN(const AxisAlignedBoundingBox3d bounds,
                        ComputeAxisAlignedBoundingBox3d(geometry));
  if (!bounds.IsEmpty()) {
    summary.bounds = bounds;
  }
  return absl::OkStatus();
}

// Summarizes the exact geometry and renderable of `geometry`. `kind` is
// `kPrimitives` when the geometry has primitive shapes, `kMesh` for a non-empty
// mesh, `kPointCloud` for a point cloud, and `kEmpty` otherwise. `bounds` is
// set only for a mesh or point cloud with at least one vertex or point.
absl::StatusOr<GeometrySummary> SummarizeGeometry(const Geometry& geometry) {
  GeometrySummary summary;
  const ExactGeometry& exact = geometry.GetExactGeometry();

  if (exact.HasPrimitiveShapes()) {
    summary.kind = GeometryKind::kPrimitives;
    summary.primitive_count = exact.GetPrimitiveShapes().size();
    if (exact.HasMesh()) {
      INTR_RETURN_IF_ERROR(PopulateMeshSummary(geometry, summary));
    }
  } else if (exact.HasMesh()) {
    INTR_RETURN_IF_ERROR(PopulateMeshSummary(geometry, summary));
  } else if (exact.HasPointCloud()) {
    INTR_RETURN_IF_ERROR(PopulatePointCloudSummary(geometry, summary));
  }

  if (const std::shared_ptr<const Renderable> renderable =
          geometry.GetRenderable();
      renderable != nullptr) {
    summary.renderable_bytes = renderable->GetGLBString().size();
  }

  return summary;
}

// Writes formatted mesh statistics from `stats` to `stdout` (in meters and
// cubic meters), including volume and volumetric centroid when closed.
void PrintMeshStats(const MeshStats& stats) {
  absl::PrintF("mesh: %d vertices, %d faces (closed: %s)\n", stats.num_vertices,
               stats.num_triangles, stats.closed ? "yes" : "no");
  if (stats.closed) {
    absl::PrintF("volume (m^3): %.5g\n", stats.volume);
    absl::PrintF("volumetric_centroid (m): [%.5g, %.5g, %.5g]\n",
                 stats.volumetric_centroid.x(), stats.volumetric_centroid.y(),
                 stats.volumetric_centroid.z());
  }
  absl::PrintF("vertex_centroid (m): [%.5g, %.5g, %.5g]\n",
               stats.vertex_centroid.x(), stats.vertex_centroid.y(),
               stats.vertex_centroid.z());
  absl::PrintF("min_circumradius (m): %.5g\n", stats.min_circumradius);
}

// Writes a human-readable summary of the geometry at `opts.exact_ref` to
// `stdout`, one `<key>: <value>` line per field. Bounds are in meters.
void PrintSummary(const InspectOptions& opts, const GeometrySummary& summary) {
  absl::PrintF("exact_ref: %s\n", opts.exact_ref);
  absl::PrintF("kind: %s\n", GeometryKindName(summary.kind));
  switch (summary.kind) {
    case GeometryKind::kEmpty:
      break;
    case GeometryKind::kPointCloud:
      absl::PrintF("points: %zu (normals: %s)\n", summary.point_count,
                   summary.has_normals ? "yes" : "no");
      break;
    case GeometryKind::kPrimitives:
      absl::PrintF("primitives: %zu\n", summary.primitive_count);
      if (summary.mesh_stats.has_value()) {
        PrintMeshStats(*summary.mesh_stats);
      }
      break;
    case GeometryKind::kMesh:
      if (summary.mesh_stats.has_value()) {
        PrintMeshStats(*summary.mesh_stats);
      }
      break;
  }
  if (summary.bounds.has_value()) {
    const eigenmath::Vector3d min = summary.bounds->GetMin();
    const eigenmath::Vector3d max = summary.bounds->GetMax();
    const eigenmath::Vector3d extents = summary.bounds->GetDiagonal();
    absl::PrintF(
        "bounds (m): min=[%.5g, %.5g, %.5g] max=[%.5g, %.5g, %.5g] "
        "extents=[%.5g, %.5g, %.5g]\n",
        min.x(), min.y(), min.z(), max.x(), max.y(), max.z(), extents.x(),
        extents.y(), extents.z());
  }
  if (summary.renderable_bytes.has_value()) {
    absl::PrintF("renderable: yes (%zu bytes)\n", *summary.renderable_bytes);
  } else {
    absl::PrintF("renderable: no\n");
  }
}

// Loads the geometry at `opts.exact_ref` (and `opts.renderable_ref`, if set)
// from `opts.input_path` and writes its summary to `stdout`.
absl::Status RunInspect(const InspectOptions& opts) {
  INTR_ASSIGN_OR_RETURN(
      const GeometryStore store,
      GeometryStore::Open(opts.input_path, GeometryStore::OpenMode::kReadOnly));
  const GeometryStorageRefs refs =
      MakeGeometryStorageRefs({.exact_geometry_ref = opts.exact_ref,
                               .renderable_ref = opts.renderable_ref});
  INTR_ASSIGN_OR_RETURN(const Geometry geometry, store.Load(refs));
  if (!opts.renderable_ref.empty() && geometry.GetRenderable() == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Renderable ref '%s' not found in '%s'",
                        opts.renderable_ref, opts.input_path));
  }
  INTR_ASSIGN_OR_RETURN(const GeometrySummary summary,
                        SummarizeGeometry(geometry));
  PrintSummary(opts, summary);
  return absl::OkStatus();
}

}  // namespace

void SetupInspectCommands(CLI::App& app) {
  const auto opts = std::make_shared<InspectOptions>();
  CLI::App* const inspect_cmd = app.add_subcommand(
      "inspect", "Inspect a stored geometry's type, size, bounds, and GLB");
  inspect_cmd
      ->add_option("-i,--input", opts->input_path,
                   "Input geometry storage directory or .gzf")
      ->required();
  inspect_cmd
      ->add_option("--exact_ref", opts->exact_ref,
                   "Exact geometry storage reference")
      ->required();
  inspect_cmd->add_option("--renderable_ref", opts->renderable_ref,
                          "Optional renderable GLB storage reference");
  inspect_cmd->callback([opts]() { ThrowIfError(RunInspect(*opts)); });
}

}  // namespace intrinsic::geo
