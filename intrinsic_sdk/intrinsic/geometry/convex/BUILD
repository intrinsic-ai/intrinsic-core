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

load(
    "//bazel:cc_macros.bzl",
    "cc_library",
)

package(default_visibility = ["//visibility:private"])

cc_library(
    name = "coacd_mesh_conversion",
    srcs = ["coacd_mesh_conversion.cc"],
    hdrs = ["coacd_mesh_conversion.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/geometry/mesh:clean_mesh",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@coacd",
    ],
)

cc_library(
    name = "compute_coacd",
    srcs = ["compute_coacd.cc"],
    hdrs = ["compute_coacd.h"],
    copts = ["-fexceptions"],
    visibility = [
        "//intrinsic_runtime/intrinsic/geometry/processing/processors:__pkg__",
        "//intrinsic_sdk/intrinsic/geometry/tools/geotk:__pkg__",
    ],
    deps = [
        ":coacd_mesh_conversion",
        "//intrinsic_sdk/intrinsic/geometry/api:exact_geometry",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry",
        "//intrinsic_sdk/intrinsic/geometry/mesh",
        "//intrinsic_sdk/intrinsic/util:demangle",
        "//intrinsic_sdk/intrinsic/util/object_store",
        "//intrinsic_sdk/intrinsic/util/object_store:memoize",
        "//intrinsic_sdk/intrinsic/util/object_store:object_ref",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@coacd",
    ],
)
