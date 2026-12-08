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

#include "intrinsic/scene/tools/sotk/sotk_io.h"

#include <CLI/CLI.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/text_format.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/validate/scene_object_validation.h"
#include "intrinsic/util/proto/get_text_proto.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::scene_object {

using ::intrinsic_proto::scene_object::v1::SceneObject;

namespace {

namespace fs = std::filesystem;

using ::intrinsic::GetTextProto;

// Copies `src` to `dst` using `options`, returning `InvalidArgumentError` on
// filesystem failure.
absl::Status CopyBundlePath(const fs::path& src, const fs::path& dst,
                            fs::copy_options options) {
  std::error_code ec;
  fs::copy(src, dst, options, ec);
  if (ec) {
    return absl::InvalidArgumentError(
        absl::StrCat("Failed to copy '", src.string(), "': ", ec.message()));
  }
  return absl::OkStatus();
}

// Copies `geometries/` and optional `file_descriptor_set.binpb` from
// `in_fs_path` into `out_fs_path` when `in_fs_path` is a distinct bundle
// directory.
absl::Status CopySourceBundleArtifacts(const fs::path& in_fs_path,
                                       const fs::path& out_fs_path) {
  std::error_code ec;
  std::error_code equiv_ec;
  if (!fs::is_directory(in_fs_path, ec) ||
      fs::equivalent(in_fs_path, out_fs_path, equiv_ec) || equiv_ec) {
    return absl::OkStatus();
  }
  if (fs::is_directory(in_fs_path / kBundleGeometriesSubdir, ec)) {
    INTR_RETURN_IF_ERROR(CopyBundlePath(
        in_fs_path / kBundleGeometriesSubdir,
        out_fs_path / kBundleGeometriesSubdir,
        fs::copy_options::overwrite_existing | fs::copy_options::recursive));
  }
  if (fs::is_regular_file(in_fs_path / kBundleFdsFilename, ec)) {
    INTR_RETURN_IF_ERROR(CopyBundlePath(in_fs_path / kBundleFdsFilename,
                                        out_fs_path / kBundleFdsFilename,
                                        fs::copy_options::overwrite_existing));
  }
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<SceneObject> LoadSceneObject(absl::string_view input_path) {
  std::error_code ec;
  const fs::path in_fs_path(input_path);
  SceneObject scene_object;
  INTR_RETURN_IF_ERROR(
      GetTextProto(fs::is_directory(in_fs_path, ec)
                       ? (in_fs_path / kBundleSceneObjectFilename).string()
                       : std::string(input_path),
                   scene_object));
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object));
  return scene_object;
}

absl::Status SaveSceneObject(const SceneObject& scene_object,
                             absl::string_view input_path,
                             absl::string_view output_path) {
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object));
  std::error_code ec;
  const fs::path out_fs_path(output_path);
  std::string target_pbtxt_path(output_path);
  if (fs::is_directory(out_fs_path, ec) ||
      (!absl::EndsWith(output_path, ".pbtxt") &&
       !absl::EndsWith(output_path, ".textproto"))) {
    fs::create_directories(out_fs_path, ec);
    if (ec) {
      return absl::InvalidArgumentError(
          absl::StrCat("Failed to create bundle directory '", output_path,
                       "': ", ec.message()));
    }
    INTR_RETURN_IF_ERROR(
        CopySourceBundleArtifacts(fs::path(input_path), out_fs_path));
    target_pbtxt_path = (out_fs_path / kBundleSceneObjectFilename).string();
  }
  std::string text_proto;
  if (!google::protobuf::TextFormat::PrintToString(scene_object, &text_proto)) {
    return absl::InternalError(absl::StrCat(
        "Failed to format SceneObject for '", target_pbtxt_path, "'"));
  }
  std::ofstream output_file{target_pbtxt_path, std::ios::out | std::ios::trunc};
  if (!(output_file << text_proto).flush()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Failed to write SceneObject to '", target_pbtxt_path, "'"));
  }
  return absl::OkStatus();
}

void ThrowIfError(const absl::Status& status) {
  if (!status.ok()) {
    absl::FPrintF(stderr, "Error: %s\n", status.message());
    throw CLI::RuntimeError(EXIT_FAILURE);
  }
}

}  // namespace intrinsic::scene_object
