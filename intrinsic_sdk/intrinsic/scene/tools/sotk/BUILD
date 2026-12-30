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

# Copyright 2026 Intrinsic Innovation LLC. All rights reserved.

load("//bazel:cc_macros.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:private"])

cc_library(
    name = "sotk_io",
    srcs = ["sotk_io.cc"],
    hdrs = ["sotk_io.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    deps = [
        "//intrinsic_sdk/intrinsic/scene/scene_object:scene_object_pbtxt",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validation",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/types:span",
        "@cli11",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)

cc_library(
    name = "inspect_commands",
    srcs = ["inspect_commands.cc"],
    hdrs = ["inspect_commands.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    tags = ["clang-tidy"],
    deps = [
        ":sotk_io",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/scene/scene_object:entity_type_label",
        "//intrinsic_sdk/intrinsic/scene/scene_object:scene_object_pretty_printer",
        "//intrinsic_sdk/intrinsic/scene/scene_object:scene_object_view",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@cli11",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:entity_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)

cc_library(
    name = "edit_commands",
    srcs = ["edit_commands.cc"],
    hdrs = ["edit_commands.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    tags = ["clang-tidy"],
    deps = [
        ":sotk_io",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/scene/processing:joint_editing",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/functional:function_ref",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/types:span",
        "@cli11",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:kinematics_component_cc_proto",
    ],
)

cc_library(
    name = "sotk_cli",
    srcs = ["sotk_cli.cc"],
    hdrs = ["sotk_cli.h"],
    copts = ["-fexceptions"],
    features = ["-use_header_modules"],
    implementation_deps = [
        ":edit_commands",
        ":inspect_commands",
        "@cli11",
    ],
    tags = ["clang-tidy"],
    deps = ["@abseil-cpp//absl/types:span"],
)

cc_binary(
    name = "sotk",
    srcs = ["sotk_main.cc"],
    tags = ["clang-tidy"],
    deps = [
        ":sotk_cli",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "@abseil-cpp//absl/types:span",
    ],
)
