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

#ifndef INTRINSIC_SCENE_TOOLS_SOTK_SOTK_IO_H_
#define INTRINSIC_SCENE_TOOLS_SOTK_SOTK_IO_H_

#include <CLI/CLI.hpp>
#include <optional>
#include <string>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"

namespace intrinsic::scene_object {

inline constexpr absl::string_view kBundleSceneObjectFilename =
    "scene_object.pbtxt";
inline constexpr absl::string_view kBundleGeometriesSubdir = "geometries";

// Registers the repeatable `--file_descriptor_set` option on `cmd`, appending
// caller-supplied binary `FileDescriptorSet` paths to `fds_paths`.
void AddFileDescriptorSetOption(CLI::App& cmd,
                                std::vector<std::string>& fds_paths);

// Reads binary `FileDescriptorSet` files from `fds_paths` and merges all
// `FileDescriptorProto` entries, deduplicating identical files by name. Returns
// `std::nullopt` when `fds_paths` is empty.
absl::StatusOr<std::optional<google::protobuf::FileDescriptorSet>>
LoadFileDescriptorSets(absl::Span<const std::string> fds_paths);

// Loads and validates a SceneObject from an unpacked bundle directory
// (`<input_path>/scene_object.pbtxt`) or a standalone textproto file at
// `input_path`, resolving `user_data` `Any` entries with optional `fds`.
absl::StatusOr<intrinsic_proto::scene_object::v1::SceneObject> LoadSceneObject(
    absl::string_view input_path,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

// Validates and writes `scene_object` to an unpacked bundle directory or
// textproto file at `output_path`, copying `geometries/` when reading from a
// distinct source bundle directory at `input_path` and expanding `user_data`
// `Any` entries with optional `fds`.
absl::Status SaveSceneObject(
    const intrinsic_proto::scene_object::v1::SceneObject& scene_object,
    absl::string_view input_path, absl::string_view output_path,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

// Writes `"Error: <message>\n"` to `stderr` and throws
// `CLI::RuntimeError(EXIT_FAILURE)` when `status` is not OK.
void ThrowIfError(const absl::Status& status);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_TOOLS_SOTK_SOTK_IO_H_
