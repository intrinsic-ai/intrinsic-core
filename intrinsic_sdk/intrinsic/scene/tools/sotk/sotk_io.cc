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
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/scene_object/scene_object_pbtxt.h"
#include "intrinsic/scene/validate/scene_object_validation.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::scene_object {

using ::intrinsic_proto::scene_object::v1::SceneObject;

namespace {

namespace fs = std::filesystem;

// Reads the raw byte contents of regular file `file_path`.
absl::StatusOr<std::string> ReadFileBytes(const fs::path& file_path) {
  std::error_code ec;
  if (!fs::is_regular_file(file_path, ec)) {
    return absl::NotFoundError(
        absl::StrCat("Missing file '", file_path.string(), "'"));
  }
  std::ifstream input_file(file_path, std::ios::in | std::ios::binary);
  if (!input_file.is_open()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Failed to open '", file_path.string(), "'"));
  }
  std::ostringstream buffer;
  buffer << input_file.rdbuf();
  if (input_file.bad()) {
    return absl::InvalidArgumentError(
        absl::StrCat("Failed to read '", file_path.string(), "'"));
  }
  return buffer.str();
}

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

// Copies `geometries/` from `in_fs_path` into `out_fs_path` when `in_fs_path`
// is a distinct bundle directory.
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
  return absl::OkStatus();
}

}  // namespace

void AddFileDescriptorSetOption(CLI::App& cmd,
                                std::vector<std::string>& fds_paths) {
  cmd.add_option("--file_descriptor_set", fds_paths,
                 "Path to a binary FileDescriptorSet proto used to resolve "
                 "user_data types. Can be repeated.");
}

absl::StatusOr<std::optional<google::protobuf::FileDescriptorSet>>
LoadFileDescriptorSets(absl::Span<const std::string> fds_paths) {
  if (fds_paths.empty()) {
    return std::nullopt;
  }
  google::protobuf::FileDescriptorSet merged;
  absl::flat_hash_set<std::string> seen_files;
  for (const std::string& path : fds_paths) {
    INTR_ASSIGN_OR_RETURN(const std::string bytes,
                          ReadFileBytes(fs::path(path)));
    google::protobuf::FileDescriptorSet file_set;
    if (!file_set.ParseFromString(bytes)) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Failed to parse binary FileDescriptorSet from '", path, "'"));
    }
    for (const google::protobuf::FileDescriptorProto& file : file_set.file()) {
      if (seen_files.insert(file.name()).second) {
        *merged.add_file() = file;
      }
    }
  }
  return merged;
}

absl::StatusOr<SceneObject> LoadSceneObject(
    absl::string_view input_path,
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  std::error_code ec;
  const fs::path in_fs_path(input_path);
  const fs::path source_path = fs::is_directory(in_fs_path, ec)
                                   ? (in_fs_path / kBundleSceneObjectFilename)
                                   : in_fs_path;
  INTR_ASSIGN_OR_RETURN(const std::string pbtxt, ReadFileBytes(source_path));
  INTR_ASSIGN_OR_RETURN(SceneObject scene_object,
                        ParseSceneObjectPbtxt(pbtxt, fds));
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object));
  return scene_object;
}

absl::Status SaveSceneObject(
    const SceneObject& scene_object, absl::string_view input_path,
    absl::string_view output_path,
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object));
  INTR_ASSIGN_OR_RETURN(const std::string text_proto,
                        FormatSceneObjectPbtxt(scene_object, fds));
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
