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

""" Intrinsic package geometry/internal/legacy/mesh. """

load("//bazel:cc_macros.bzl", "cc_library")

package(default_visibility = [
    "//intrinsic_runtime/intrinsic/geometry:__subpackages__",
    "//intrinsic_sdk/intrinsic/geometry:__subpackages__",
])

cc_library(
    name = "concatenate_meshes",
    srcs = ["concatenate_meshes.cc"],
    hdrs = ["concatenate_meshes.h"],
    deps = [
        ":remove_duplicate_vertices_from_mesh",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_library(
    name = "load_mesh_file_with_scale",
    srcs = ["load_mesh_file_with_scale.cc"],
    hdrs = ["load_mesh_file_with_scale.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/internal/mesh/io:load_mesh_from_file",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/scene/sdf:sdf_path_resolver",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "triangle_mesh_riegeli_coder",
    srcs = ["triangle_mesh_riegeli_coder.cc"],
    hdrs = ["triangle_mesh_riegeli_coder.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/shapes",
        "//intrinsic_sdk/intrinsic/marshal:riegeli_proto_coder",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:triangle_mesh_cc_proto",
    ],
)

cc_library(
    name = "memoized_mesh_from_triangle_mesh",
    srcs = ["memoized_mesh_from_triangle_mesh.cc"],
    hdrs = ["memoized_mesh_from_triangle_mesh.h"],
    deps = [
        ":mesh_from_triangle_mesh",
        ":triangle_mesh_riegeli_coder",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/shapes",
        "//intrinsic_sdk/intrinsic/util/object_store:memoize",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "@abseil-cpp//absl/status:statusor",
    ],
)

cc_library(
    name = "mesh_from_triangle_mesh",
    srcs = ["mesh_from_triangle_mesh.cc"],
    hdrs = ["mesh_from_triangle_mesh.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/shapes",
        "@abseil-cpp//absl/status:statusor",
        "@com_gitlab_libeigen_eigen//:eigen",
    ],
)

cc_library(
    name = "mesh_volume",
    srcs = ["mesh_volume.cc"],
    hdrs = ["mesh_volume.h"],
    deps = [
        ":remove_duplicate_vertices_from_mesh",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
    ],
)

cc_library(
    name = "mesh_primitives",
    srcs = ["mesh_primitives.cc"],
    hdrs = ["mesh_primitives.h"],
    visibility = [
        "//intrinsic/world/conversion:__subpackages__",
        "//intrinsic_runtime/intrinsic/geometry:__subpackages__",
        "//intrinsic_runtime/intrinsic/scene:__subpackages__",
        "//intrinsic_sdk/intrinsic/geometry:__subpackages__",
        "//intrinsic_sdk/intrinsic/scene:__subpackages__",
    ],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/numeric:bits",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@com_gitlab_libeigen_eigen//:eigen",
    ],
)

cc_library(
    name = "remove_duplicate_vertices_from_mesh",
    srcs = ["remove_duplicate_vertices_from_mesh.cc"],
    hdrs = ["remove_duplicate_vertices_from_mesh.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath:eigen_matrix_hash",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/meta:type_traits",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@com_gitlab_libeigen_eigen//:eigen",
    ],
)

cc_library(
    name = "mesh_from_primitives",
    srcs = ["mesh_from_primitives.cc"],
    hdrs = ["mesh_from_primitives.h"],
    deps = [
        ":concatenate_meshes",
        ":mesh_primitives",
        "//intrinsic_sdk/intrinsic/geometry/api:affine_transform_of",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/shapes",
        "//intrinsic_sdk/intrinsic/geometry/shapes:geometry_shape",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)
