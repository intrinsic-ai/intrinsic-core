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

load("//bazel:cc_macros.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:private"])

cc_library(
    name = "inspect_commands",
    srcs = ["inspect_commands.cc"],
    hdrs = ["inspect_commands.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/api:axis_aligned_bounding_box_3d",
        "//intrinsic_sdk/intrinsic/geometry/api:compute_axis_aligned_bounding_box_3d",
        "//intrinsic_sdk/intrinsic/geometry/api:exact_geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:renderable",
        "//intrinsic_sdk/intrinsic/geometry/mesh:compute_mesh_stats",
        "//intrinsic_sdk/intrinsic/geometry/mesh:mesh_stats",
        "//intrinsic_sdk/intrinsic/geometry/shapes",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_store",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "process_io",
    srcs = ["process_io.cc"],
    hdrs = ["process_io.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        "//intrinsic_sdk/intrinsic/geometry/api:exact_geometry",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/strings:str_format",
    ],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_store",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/types:span",
        "@cli11",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
)

cc_library(
    name = "coacd_command",
    srcs = ["coacd_command.cc"],
    hdrs = ["coacd_command.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":process_io",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/convex:compute_coacd",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:str_format",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "remesh_command",
    srcs = ["remesh_command.cc"],
    hdrs = ["remesh_command.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":process_io",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/remesh:remesh_mesh",
        "//intrinsic_sdk/intrinsic/geometry/remesh:remesh_mesh_memoize",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "simplify_command",
    srcs = ["simplify_command.cc"],
    hdrs = ["simplify_command.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":process_io",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:simplify_mesh_strict_memoize",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "simplify_visual_command",
    srcs = ["simplify_visual_command.cc"],
    hdrs = ["simplify_visual_command.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":process_io",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:simplify_preserving_appearance_memoize",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_storage_refs_cc_proto",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "process_commands",
    srcs = ["process_commands.cc"],
    hdrs = ["process_commands.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":coacd_command",
        ":remesh_command",
        ":simplify_command",
        ":simplify_visual_command",
    ],
    tags = ["clang-tidy"],
    deps = ["@cli11"],
)

cc_library(
    name = "geotk_cli",
    srcs = ["geotk_cli.cc"],
    hdrs = ["geotk_cli.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":inspect_commands",
        ":process_commands",
        "@cli11",
    ],
    tags = ["clang-tidy"],
    deps = ["@abseil-cpp//absl/types:span"],
)

cc_binary(
    name = "geotk",
    srcs = ["geotk_main.cc"],
    tags = ["clang-tidy"],
    deps = [
        ":geotk_cli",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "@abseil-cpp//absl/types:span",
    ],
)
