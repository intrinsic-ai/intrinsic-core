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

// Offline geometry storage abstractions supporting local geometry directories
// and `.gzf` archives.

#ifndef INTRINSIC_GEOMETRY_STORAGE_GEOMETRY_STORE_H_
#define INTRINSIC_GEOMETRY_STORAGE_GEOMETRY_STORE_H_

#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/scene/gzfile/gzfile.h"

namespace intrinsic::geo {

// Storage references passed on the command line. The fields are views and must
// outlive the call they're passed to. An empty `renderable_ref` means the
// geometry has no separately stored renderable.
struct GeometryRefSpec {
  absl::string_view exact_geometry_ref;
  absl::string_view renderable_ref;
};

// Builds a `GeometryStorageRefs` proto from CLI reference strings.
// When `spec.renderable_ref` is non-empty, `keep_renderable` is set to true.
[[nodiscard]] intrinsic_proto::geometry::v1::GeometryStorageRefs
MakeGeometryStorageRefs(const GeometryRefSpec& spec);

// RAII wrapper around a `GeometryLibrary` backed by either a local geometry
// directory or a `.gzf` archive.
class GeometryStore {
 public:
  enum class OpenMode {
    kReadWrite,
    kReadOnly,
  };

  // Opens a geometry store at `storage_path`:
  // - Paths ending in `.gzf` open a GZF-backed `GeometryLibrary`. In
  //   `kReadWrite` mode, missing parent directories are created and a missing
  //   archive is written on Flush().
  // - Any other path opens a file-system `GeometryLibrary` rooted at
  //   `storage_path`. In `kReadWrite` mode the directory is created if missing.
  //
  // Returns InvalidArgumentError if `storage_path` is empty, is not a regular
  // file (for `.gzf` paths) or a directory (for other paths), or can't be
  // inspected or created. In `kReadOnly` mode, returns NotFoundError if
  // `storage_path` doesn't exist.
  static absl::StatusOr<GeometryStore> Open(
      absl::string_view storage_path, OpenMode mode = OpenMode::kReadWrite);

  GeometryStore(GeometryStore&&) noexcept = default;
  GeometryStore& operator=(GeometryStore&& other) noexcept;
  GeometryStore(const GeometryStore&) = delete;
  GeometryStore& operator=(const GeometryStore&) = delete;

  // Loads the geometry that `refs` points to. Returns an error if a ref isn't
  // in the store or can't be parsed.
  absl::StatusOr<Geometry> Load(
      const intrinsic_proto::geometry::v1::GeometryStorageRefs& refs) const;

  // Saves `geometry` and returns the refs it was stored under. Returns
  // FailedPreconditionError if the store was opened read-only. For `.gzf`
  // stores, call Flush() afterwards to write the changes to disk.
  absl::StatusOr<intrinsic_proto::geometry::v1::GeometryStorageRefs> Save(
      const Geometry& geometry);

  // Flushes any buffered writes (required to surface errors for `.gzf` stores).
  // A no-op for read-only stores.
  absl::Status Flush();

  // Drops writes that haven't been flushed, for example after a failed save, so
  // a `.gzf` archive on disk is left as of the last Flush() (or not created).
  // Directory stores write each geometry during Save(), so this is a no-op for
  // them. The store must not be used afterwards, except to destroy it.
  void Discard();

 private:
  static absl::StatusOr<GeometryStore> OpenGzf(absl::string_view storage_path,
                                               OpenMode mode);
  static absl::StatusOr<GeometryStore> OpenDirectory(
      absl::string_view storage_path, OpenMode mode);

  GeometryStore(std::unique_ptr<GZFile> gzfile,
                std::unique_ptr<GeometryLibrary> library, bool read_only);

  // `gzfile_` must outlive `library_` when backed by a `.gzf` archive.
  std::unique_ptr<GZFile> gzfile_;
  std::unique_ptr<GeometryLibrary> library_;
  bool read_only_ = false;
};

}  // namespace intrinsic::geo

#endif  // INTRINSIC_GEOMETRY_STORAGE_GEOMETRY_STORE_H_
