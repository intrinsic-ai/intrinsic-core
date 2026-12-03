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

#include "intrinsic/scene/sdf/scene_object_to_zipped_sdf.h"

#include <filesystem>
#include <string>
#include <system_error>

#include "absl/cleanup/cleanup.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_replace.h"
#include "intrinsic/scene/sdf/scene_object_to_sdf.h"
#include "intrinsic/util/archive/zip.h"
#include "intrinsic/util/file_helpers.h"
#include "intrinsic/util/status/status_macros.h"
#include "ortools/base/file.h"
#include "ortools/base/filesystem.h"
#include "ortools/base/options.h"
#include "ortools/base/path.h"

namespace intrinsic {
namespace scene_object {
namespace {

using ::intrinsic::CreateUniqueTempDir;
using ::intrinsic::ZipDirectory;
using ::intrinsic::sdf::SceneObjectToSdf;
using ::intrinsic::sdf::SceneObjectToSdfOptions;
using ::intrinsic_proto::scene_object::v1::SceneObject;

}  // namespace

absl::StatusOr<std::string> SceneObjectToZippedSdf(
    const SceneObject& scene_object, const SceneObjectToSdfOptions& options) {
  INTR_ASSIGN_OR_RETURN(const std::string temp_root,
                        CreateUniqueTempDir("export"));
  const absl::Cleanup cleanup = [&temp_root]() {
    std::error_code ec;
    std::filesystem::remove_all(temp_root, ec);
  };

  const std::string base_path = file::JoinPath(temp_root, "content");
  INTR_RETURN_IF_ERROR(file::RecursivelyCreateDir(base_path, file::Defaults()));

  const std::string sdf_path = file::JoinPath(base_path, "model.sdf");
  const std::string meshes_dir = file::JoinPath(base_path, "meshes");

  SceneObjectToSdfOptions sdf_options = options;
  sdf_options.save_geopath.clear();
  if (sdf_options.geometry_deserializer.has_value() &&
      *sdf_options.geometry_deserializer != nullptr) {
    INTR_RETURN_IF_ERROR(
        file::RecursivelyCreateDir(meshes_dir, file::Defaults()));
    sdf_options.save_geopath = meshes_dir;
  }

  INTR_ASSIGN_OR_RETURN(std::string sdf_content,
                        SceneObjectToSdf(scene_object, sdf_options));

  // Makes the mesh URIs relative to the SDF.
  if (sdf_options.geometry_deserializer.has_value() &&
      *sdf_options.geometry_deserializer != nullptr) {
    absl::StrReplaceAll({{meshes_dir, "meshes"}}, &sdf_content);
  }
  INTR_RETURN_IF_ERROR(
      file::SetContents(sdf_path, sdf_content, file::Defaults()));

  // Zips the entire base_path directory into a sibling file inside temp_root.
  const std::string zip_path = file::JoinPath(temp_root, "export.zip");

  INTR_RETURN_IF_ERROR(ZipDirectory(base_path, zip_path));

  std::string zip_archive;
  INTR_RETURN_IF_ERROR(
      file::GetContents(zip_path, &zip_archive, file::Defaults()));
  return zip_archive;
}

}  // namespace scene_object
}  // namespace intrinsic
