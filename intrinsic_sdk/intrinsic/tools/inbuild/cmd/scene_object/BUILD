# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

load("//intrinsic_sdk/bazel:go_macros.bzl", "go_library")

package(
    default_visibility = ["//visibility:private"],
)

go_library(
    name = "bundle",
    srcs = ["bundle.go"],
    importpath = "intrinsic/tools/inbuild/cmd/scene_object/bundle",
    deps = [
        "//intrinsic_sdk/intrinsic/assets/scene_objects/build_defs:sceneobjectgen",
        "//intrinsic_sdk/intrinsic/scene/gzfile:gzffile",
        "//intrinsic_sdk/intrinsic/scene/util/go:sceneobjectdirectory",
        "@com_github_spf13_cobra//:go_default_library",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_go_proto",
    ],
)

go_library(
    name = "scene_object",
    srcs = ["scene_object.go"],
    importpath = "intrinsic/tools/inbuild/cmd/scene_object",
    visibility = ["//intrinsic_sdk/intrinsic/tools/inbuild/cmd:__pkg__"],
    deps = [
        ":bundle",
        "@com_github_spf13_cobra//:cobra",
    ],
)
