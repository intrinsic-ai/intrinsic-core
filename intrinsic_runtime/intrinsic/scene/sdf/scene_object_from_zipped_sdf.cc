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

#include "intrinsic/scene/sdf/scene_object_from_zipped_sdf.h"

#include <array>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/strings/strip.h"
#include "absl/strings/substitute.h"
#include "intrinsic/geometry/storage/geometry_serializer.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/sdf/scene_object_from_sdf.h"
#include "intrinsic/scene/sdf/sdf_path_resolver.h"
#include "intrinsic/util/archive/unzip.h"
#include "intrinsic/util/status/status_macros.h"
#include "ortools/base/path.h"
#include "ortools/base/temp_path.h"

namespace intrinsic::scene_object {

namespace fs = std::filesystem;

namespace {
// Resolves sdf uri fields relative to root_dir. This is useful for self
// contained sdf packages.
constexpr absl::string_view kDefaultModelFileName = "model.sdf";
constexpr auto kDirectoriesToSkip =
    std::to_array<absl::string_view>({"__MACOSX"});

::intrinsic::sdf::UriResolver RootDirUriResolver(
    absl::string_view root_dir_view) {
  return [root_dir = std::string(root_dir_view)](
             const std::string& uri) -> absl::StatusOr<std::string> {
    if (absl::StartsWith(uri, "/")) {
      return uri;
    }
    absl::string_view uri_view(uri);
    if (absl::ConsumePrefix(&uri_view, "file://")) {
      return file::JoinPath(root_dir, uri_view);
    }
    if (absl::ConsumePrefix(&uri_view, "model://")) {
      return file::JoinPath(root_dir, uri_view);
    }
    return file::JoinPath(root_dir, uri);
  };
}

// Searches for the main entry point sdf file from the root directory of a self
// contained sdf scene.
absl::StatusOr<std::string> FindMainSdfFile(absl::string_view sdf_root_dir) {
  std::vector<std::string> all_sdfs;
  std::error_code dir_err;

  // Finds all SDFs recursively, skipping kDirectoriesToSkip.
  auto dir_it =
      fs::recursive_directory_iterator(std::string(sdf_root_dir), dir_err);
  if (dir_err) {
    return absl::InternalError(absl::Substitute(
        "Failed to open directory $0: $1", sdf_root_dir, dir_err.message()));
  }

  for (; dir_it != fs::recursive_directory_iterator();
       dir_it.increment(dir_err)) {
    if (dir_err) {
      return absl::InternalError(
          absl::Substitute("Error while iterating over directory $0: $1",
                           sdf_root_dir, dir_err.message()));
    }
    const auto& path = dir_it->path();
    const bool should_skip = absl::c_any_of(path, [](const auto& part) {
      return absl::c_linear_search(kDirectoriesToSkip, part.native());
    });
    if (should_skip) {
      // Skips descending into this directory.
      dir_it.disable_recursion_pending();
      continue;
    }

    if (dir_it->is_regular_file() && path.extension() == ".sdf") {
      all_sdfs.push_back(path.string());
    }
  }

  if (all_sdfs.empty()) {
    return absl::NotFoundError(absl::Substitute(
        "No sdf files found in sdf root directory $0", sdf_root_dir));
  }

  // Case 1: returns the single SDF.
  if (all_sdfs.size() == 1) {
    return all_sdfs.front();
  }

  // Case 2: returns the single SDF found in the root directory.
  std::vector<std::string> top_level_sdfs;
  absl::c_copy_if(all_sdfs, std::back_inserter(top_level_sdfs),
                  [&](const std::string& file_path) {
                    return fs::path(file_path).parent_path() ==
                           fs::path(std::string(sdf_root_dir));
                  });

  if (top_level_sdfs.size() == 1) {
    return top_level_sdfs.front();
  }

  // Case 3: returns the single model.sdf found in the root directory.
  auto model_it =
      absl::c_find_if(top_level_sdfs, [](const std::string& file_path) {
        return fs::path(file_path).filename() == kDefaultModelFileName;
      });
  if (model_it != top_level_sdfs.end()) {
    return *model_it;
  }

  // Case 4: returns an error for multiple SDFs.
  std::vector<std::string> relative_sdfs;
  relative_sdfs.reserve(all_sdfs.size());
  for (const auto& file_path : all_sdfs) {
    relative_sdfs.emplace_back(absl::StripPrefix(file_path, sdf_root_dir));
  }
  return absl::NotFoundError(absl::Substitute(
      "Multiple SDF files found, but none are the obvious entry point (single "
      "SDF, single top-level SDF, or top-level model.sdf). Discovered files: "
      "[$0]",
      absl::StrJoin(relative_sdfs, ", ")));
}

}  // namespace

absl::StatusOr<intrinsic_proto::scene_object::v1::SceneObject>
SceneObjectFromZippedSdf(absl::string_view zipped_data,
                         GeometrySerializer& geometry_serializer,
                         const SceneObjectFromSdfOptions& options) {
  const TempPath temp_path("/tmp/");
  INTR_RETURN_IF_ERROR(UnzipData(zipped_data, temp_path.path(),
                                 {.strip_common_prefix_directories = true}));

  return SceneObjectFromSdfInDirectory(temp_path.path(), geometry_serializer,
                                       options);
}

absl::StatusOr<intrinsic_proto::scene_object::v1::SceneObject>
SceneObjectFromSdfInDirectory(absl::string_view sdf_root_directory,
                              GeometrySerializer& geometry_serializer,
                              const SceneObjectFromSdfOptions& options) {
  auto main_sdf_file = FindMainSdfFile(sdf_root_directory);
  if (!main_sdf_file.ok()) {
    return absl::NotFoundError(absl::Substitute(
        "Cannot find main SDF file to import as SceneObject. error: $0.",
        main_sdf_file.status().ToString(
            absl::StatusToStringMode::kWithNoExtraData)));
  }

  // Uses the directory containing the main SDF as the root for URI resolution.
  const std::string actual_root_dir =
      std::string(file::Dirname(*main_sdf_file));
  auto scene_object = SceneObjectFromSdfFile(
      *main_sdf_file, RootDirUriResolver(actual_root_dir), geometry_serializer,
      options);
  if (!scene_object.ok()) {
    return absl::InvalidArgumentError(absl::Substitute(
        "Failed to convert SDF file $0 to SceneObject. error: $1.",
        file::Basename(*main_sdf_file),
        scene_object.status().ToString(
            absl::StatusToStringMode::kWithNoExtraData)));
  }
  return *scene_object;
}

}  // namespace intrinsic::scene_object
