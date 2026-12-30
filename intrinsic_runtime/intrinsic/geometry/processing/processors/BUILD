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

""" Intrinsic package geometry/api/processing. """

load("//bazel:cc_macros.bzl", "cc_library")

package(default_visibility = ["//intrinsic:intrinsic_internal"])

cc_library(
    name = "noop_processor",
    srcs = ["noop_processor.cc"],
    hdrs = ["noop_processor.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "@abseil-cpp//absl/status:statusor",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "convex_hull_processor",
    srcs = ["convex_hull_processor.cc"],
    hdrs = ["convex_hull_processor.h"],
    copts = ["-fexceptions"] + select({
        "@platforms//cpu:x86_32": ["-frounding-math"],
        "@platforms//cpu:x86_64": ["-frounding-math"],
        "//conditions:default": [],
    }),
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/api:compute_convex_hull",
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status:statusor",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "alpha_wrap_processor",
    srcs = ["alpha_wrap_processor.cc"],
    hdrs = ["alpha_wrap_processor.h"],
    copts = ["-fexceptions"] + select({
        "@platforms//cpu:x86_32": ["-frounding-math"],
        "@platforms//cpu:x86_64": ["-frounding-math"],
        "//conditions:default": [],
    }),
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/api:construct_alpha_hull",
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "mesh_simplification_processor",
    srcs = ["mesh_simplification_processor.cc"],
    hdrs = ["mesh_simplification_processor.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:simplify_mesh_strict_memoize",
        "//intrinsic_sdk/intrinsic/geometry/internal/util:timeout_predicate",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/time",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "scale_processor",
    srcs = ["scale_processor.cc"],
    hdrs = ["scale_processor.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/api:apply_transform",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "coacd_processor",
    srcs = ["coacd_processor.cc"],
    hdrs = ["coacd_processor.h"],
    copts = ["-fexceptions"] + select({
        "@platforms//cpu:x86_32": ["-frounding-math"],
        "@platforms//cpu:x86_64": ["-frounding-math"],
        "//conditions:default": [],
    }),
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/convex:compute_coacd",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "voxel_remeshing_processor",
    srcs = ["voxel_remeshing_processor.cc"],
    hdrs = ["voxel_remeshing_processor.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/remesh:remesh_mesh",
        "//intrinsic_sdk/intrinsic/geometry/remesh:remesh_mesh_memoize",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)

cc_library(
    name = "visual_simplification_processor",
    srcs = ["visual_simplification_processor.cc"],
    hdrs = ["visual_simplification_processor.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/processing:processor",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:simplify_preserving_appearance_memoize",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
    ],
)
