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

load("//bazel:cc_macros.bzl", "cc_library")

package(
    default_visibility = [
        "//intrinsic:intrinsic_internal",
    ],
)

cc_library(
    name = "mjspec_utils",
    srcs = ["mjspec_utils.cc"],
    hdrs = ["mjspec_utils.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/status:status_builder",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:string_view",
        "@mujoco",
    ],
)

cc_library(
    name = "joint_to_mjspec",
    srcs = ["joint_to_mjspec.cc"],
    hdrs = ["joint_to_mjspec.h"],
    deps = [
        ":mjspec_utils",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/util/status:status_builder",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@intrinsic_apis//intrinsic/world/proto:kinematics_component_cc_proto",
        "@mujoco",
    ],
)
