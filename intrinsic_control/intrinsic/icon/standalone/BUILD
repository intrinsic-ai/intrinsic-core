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

load("//bazel:cc_macros.bzl", "cc_binary", "cc_library", "cc_test")
load("//intrinsic/world/tools:scene_object_world.bzl", "scene_object_world")

package(default_visibility = ["//visibility:private"])

cc_library(
    name = "scene_object_world_adapter",
    srcs = ["scene_object_world_adapter.cc"],
    hdrs = ["scene_object_world_adapter.h"],
    deps = [
        "//intrinsic/world",
        "//intrinsic/world/objects:object_world",
        "//intrinsic_runtime/intrinsic/world/service:object_world_service",
        "//intrinsic_runtime/intrinsic/world/service:world_storage",
        "//intrinsic_sdk/intrinsic/geometry/storage:dummy_storage",
        "//intrinsic_sdk/intrinsic/scene/gzfile",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_grpc_proto",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@com_github_grpc_grpc//:grpc++",
    ],
)

cc_binary(
    name = "scene_object_world_adapter_main",
    srcs = ["scene_object_world_adapter_main.cc"],
    visibility = ["//intrinsic_control/intrinsic/icon/standalone:__subpackages__"],
    deps = [
        ":scene_object_world_adapter",
        "//intrinsic/world",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_sdk/intrinsic/util/grpc",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/synchronization",
        "@com_github_grpc_grpc//:grpc++",
    ],
)

scene_object_world(
    name = "kuka_kr6_test_world",
    testonly = True,
    scene_objects = {
        "robot": "//intrinsic_control/intrinsic/models/robot_definitions/kuka:kr6_r900_2_scene_object",
    },
    visibility = ["//intrinsic_control/intrinsic/icon/standalone:__subpackages__"],
)

cc_test(
    name = "scene_object_world_adapter_test",
    size = "small",
    srcs = ["scene_object_world_adapter_test.cc"],
    data = [":kuka_kr6_test_world.gzf"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":scene_object_world_adapter",
        "//intrinsic/world",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_ids",
        "//intrinsic_sdk/intrinsic/world/objects:world_object",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_grpc_proto",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

filegroup(
    name = "standalone_core",
    srcs = [
        "README.md",
        ":scene_object_world_adapter_main",
    ],
    visibility = ["//intrinsic_control:__pkg__"],
)
