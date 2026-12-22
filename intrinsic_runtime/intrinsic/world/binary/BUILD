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

load("//bazel:cc_macros.bzl", "cc_binary")
load("//intrinsic_sdk/bazel:cc_oci_image.bzl", "cc_oci_image")
load("//intrinsic_sdk/bazel:container.bzl", "container_layer")

package(default_visibility = [
    "//visibility:private",
])

cc_binary(
    name = "world_binary",
    srcs = ["world_binary.cc"],
    linkopts = ["-lresolv"],
    deps = [
        "//intrinsic/conductor",
        "//intrinsic/conductor:resource_world_wrapper_cc",
        "//intrinsic/stats:opencensus",
        "//intrinsic/world",
        "//intrinsic/world/pubsub:tf_echo_guard",
        "//intrinsic/world/pubsub:world_tf_publisher",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_runtime/intrinsic/geometry/storage:cas_and_kvstore_storage",
        "//intrinsic_runtime/intrinsic/geometry/storage:cas_client",
        "//intrinsic_runtime/intrinsic/geometry/storage:cas_storage",
        "//intrinsic_runtime/intrinsic/geometry/storage:geo_cache",
        "//intrinsic_runtime/intrinsic/world/service:object_world_service",
        "//intrinsic_runtime/intrinsic/world/service:world_service_cc_grpc_proto",
        "//intrinsic_runtime/intrinsic/world/service:world_storage",
        "//intrinsic_runtime/intrinsic/world/service:worldservice_impl",
        "//intrinsic_runtime/intrinsic/world/service/updater:world_updater",
        "//intrinsic_sdk/intrinsic/assets/instances/connect:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/connect/cc/grpc:channel",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_library",
        "//intrinsic_sdk/intrinsic/logging:data_logger_client",
        "//intrinsic_sdk/intrinsic/platform/pubsub",
        "//intrinsic_sdk/intrinsic/platform/pubsub:kvstore",
        "//intrinsic_sdk/intrinsic/util:macros",
        "//intrinsic_sdk/intrinsic/util/grpc",
        "//intrinsic_sdk/intrinsic/util/status:log_if_error",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_grpc_proto",
        "@abseil-cpp//absl/base:log_severity",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/functional:any_invocable",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@intrinsic_apis//intrinsic/assets/proto/v1:asset_instances_cc_grpc",
        "@intrinsic_apis//intrinsic/storage/content_addressable_storage/proto:cas_service_cc_grpc_proto",
    ],
)

filegroup(
    name = "world-template",
    srcs = [
        "world.yaml",
    ],
    visibility = [
        "//intrinsic:intrinsic_internal",
    ],
)

# Place waitforservices under the runtime intrinsic path so the container's
# intrinsic symlink resolves it.
container_layer(
    name = "waitforservices_layer",
    directory = "/intrinsic_runtime/intrinsic/kubernetes/waitforservices",
    files = ["//intrinsic/kubernetes/waitforservices"],
)

cc_oci_image(
    name = "world-image",
    binary = ":world_binary",
    data_path = "/",
    extra_tars = [":waitforservices_layer"],
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)
