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

#include "intrinsic/geometry/storage/geometry_store.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "intrinsic/geometry/api/geometry.h"
#include "intrinsic/geometry/proto/v1/geometry_storage_refs.pb.h"
#include "intrinsic/geometry/storage/file_system_storage.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/geometry/storage/gzf_storage.h"
#include "intrinsic/scene/gzfile/gzfile.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::geo {
namespace {

namespace fs = std::filesystem;

using ::intrinsic_proto::geometry::v1::GeometryStorageRefs;

// Returns the file type at `path`, or `file_type::not_found` if nothing is
// there. Returns an error only when the file system can't be queried (for
// example, permission denied), so callers never mistake that for "missing".
absl::StatusOr<fs::file_type> GetFileType(const fs::path& path) {
  std::error_code error_code;
  const fs::file_status status = fs::status(path, error_code);
  if (status.type() == fs::file_type::not_found) {
    return fs::file_type::not_found;
  }
  if (error_code) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Failed to inspect '", path.string(), "': ", error_code.message()));
  }
  return status.type();
}

// Creates `dir_path` and any missing parents.
absl::Status CreateDirectories(const fs::path& dir_path) {
  std::error_code error_code;
  fs::create_directories(dir_path, error_code);
  if (error_code) {
    return absl::InvalidArgumentError(
        absl::StrCat("Failed to create directory '", dir_path.string(),
                     "': ", error_code.message()));
  }
  return absl::OkStatus();
}

}  // namespace

GeometryStorageRefs MakeGeometryStorageRefs(const GeometryRefSpec& spec) {
  GeometryStorageRefs refs;
  refs.set_exact_geometry_ref(spec.exact_geometry_ref);
  if (!spec.renderable_ref.empty()) {
    refs.set_renderable_ref(spec.renderable_ref);
    refs.set_keep_renderable(true);
  }
  return refs;
}

GeometryStore::GeometryStore(std::unique_ptr<GZFile> gzfile,
                             std::unique_ptr<GeometryLibrary> library,
                             bool read_only)
    : gzfile_(std::move(gzfile)),
      library_(std::move(library)),
      read_only_(read_only) {}

GeometryStore& GeometryStore::operator=(GeometryStore&& other) noexcept {
  if (this != &other) {
    library_.reset();
    gzfile_ = std::move(other.gzfile_);
    library_ = std::move(other.library_);
    read_only_ = other.read_only_;
  }
  return *this;
}

absl::StatusOr<GeometryStore> GeometryStore::OpenGzf(
    absl::string_view storage_path, OpenMode mode) {
  const bool read_only = mode == OpenMode::kReadOnly;
  const fs::path gzf_path(storage_path);
  INTR_ASSIGN_OR_RETURN(const fs::file_type type, GetFileType(gzf_path));
  const bool exists = type != fs::file_type::not_found;
  if (exists && type != fs::file_type::regular) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Geometry archive path must be a regular file: '", storage_path, "'"));
  }
  if (!exists) {
    if (read_only) {
      return absl::NotFoundError(
          absl::StrCat("Geometry archive not found: '", storage_path, "'"));
    }
    // Fail now rather than in Flush(), after the caller has done its work.
    if (gzf_path.has_parent_path()) {
      INTR_RETURN_IF_ERROR(CreateDirectories(gzf_path.parent_path()));
    }
  }

  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<GZFile> gzfile,
      exists ? GZFile::Open(storage_path) : GZFile::Create(storage_path));
  std::unique_ptr<GeometryLibrary> library =
      read_only ? GetReadOnlyGzfGeometryLibrary(*gzfile)
                : GetGzfGeometryLibrary(*gzfile);
  return GeometryStore(std::move(gzfile), std::move(library), read_only);
}

absl::StatusOr<GeometryStore> GeometryStore::OpenDirectory(
    absl::string_view storage_path, OpenMode mode) {
  const bool read_only = mode == OpenMode::kReadOnly;
  const fs::path dir_path(storage_path);
  INTR_ASSIGN_OR_RETURN(const fs::file_type type, GetFileType(dir_path));
  if (type == fs::file_type::not_found) {
    if (read_only) {
      return absl::NotFoundError(
          absl::StrCat("Geometry directory not found: '", storage_path, "'"));
    }
    INTR_RETURN_IF_ERROR(CreateDirectories(dir_path));
  } else if (type != fs::file_type::directory) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Storage path must be a directory or .gzf file: '", storage_path, "'"));
  }

  return GeometryStore(/*gzfile=*/nullptr,
                       GetFileSystemGeometryLibrary(dir_path.string()),
                       read_only);
}

absl::StatusOr<GeometryStore> GeometryStore::Open(
    absl::string_view storage_path, OpenMode mode) {
  if (storage_path.empty()) {
    return absl::InvalidArgumentError("Storage path must not be empty.");
  }
  if (absl::EndsWith(storage_path, ".gzf")) {
    return OpenGzf(storage_path, mode);
  }
  return OpenDirectory(storage_path, mode);
}

absl::StatusOr<Geometry> GeometryStore::Load(
    const GeometryStorageRefs& refs) const {
  return library_->Deserializer().GetGeometry(
      refs, /*material_properties=*/std::nullopt);
}

absl::StatusOr<GeometryStorageRefs> GeometryStore::Save(
    const Geometry& geometry) {
  if (read_only_) {
    return absl::FailedPreconditionError(
        "Cannot save to a read-only GeometryStore.");
  }
  return library_->Serializer().SaveGeometry(geometry, SaveGeometryOptions{});
}

absl::Status GeometryStore::Flush() {
  if (!read_only_ && gzfile_ != nullptr) {
    return gzfile_->Flush();
  }
  return absl::OkStatus();
}

void GeometryStore::Discard() {
  if (gzfile_ != nullptr) {
    gzfile_->Discard();
  }
}

}  // namespace intrinsic::geo
