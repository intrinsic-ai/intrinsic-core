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

"""Mesh remeshing algorithms (meshoptimizer voxel remeshing, etc.)."""

load("//bazel:cc_macros.bzl", "cc_library")

package(default_visibility = [
    "//intrinsic_runtime/intrinsic/geometry:__subpackages__",
    "//intrinsic_sdk/intrinsic/geometry:__subpackages__",
])

cc_library(
    name = "remesh_mesh",
    srcs = ["remesh_mesh.cc"],
    hdrs = ["remesh_mesh.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/api:axis_aligned_bounding_box_3d",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/mesh_simplification:meshopt_buffers",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@meshoptimizer",
    ],
)

cc_library(
    name = "remesh_mesh_memoize",
    srcs = ["remesh_mesh_memoize.cc"],
    hdrs = ["remesh_mesh_memoize.h"],
    tags = ["clang-tidy"],
    deps = [
        ":remesh_mesh",
        "//intrinsic_sdk/intrinsic/geometry/api:exact_geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util:demangle",
        "//intrinsic_sdk/intrinsic/util/object_store:memoize",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
    ],
)
