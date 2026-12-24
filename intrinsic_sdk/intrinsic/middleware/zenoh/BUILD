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

load("@rules_cc//cc:cc_library.bzl", "cc_library")

cc_library(
    name = "imw_zenoh",
    srcs = [
        "imw_zenoh.cc",
        "imw_zenoh_data_callback_context.cc",
        "imw_zenoh_globals.cc",
        "imw_zenoh_liveliness_subscription.cc",
        "imw_zenoh_publisher.cc",
        "imw_zenoh_query_context.cc",
        "imw_zenoh_queryable.cc",
        "imw_zenoh_queryable_context.cc",
        "imw_zenoh_subscription.cc",
    ],
    hdrs = [
        "imw_zenoh.h",
        "imw_zenoh_data_callback_context.h",
        "imw_zenoh_liveliness_get_context.h",
        "imw_zenoh_liveliness_subscription.h",
        "imw_zenoh_liveliness_token.h",
        "imw_zenoh_publisher.h",
        "imw_zenoh_query_context.h",
        "imw_zenoh_queryable.h",
        "imw_zenoh_queryable_context.h",
        "imw_zenoh_reply_context.h",
        "imw_zenoh_subscription.h",
    ],
    linkstatic = True,
    visibility = [
        "//intrinsic_sdk/intrinsic/middleware:__subpackages__",
        "//intrinsic_sdk/intrinsic/platform/pubsub/zenoh_util:__pkg__",
    ],
    deps = [
        ":imw_zenoh_shm_buffer",
        "//intrinsic_sdk/intrinsic/middleware:imw_interface",
        "//intrinsic_sdk/intrinsic/middleware/buffers:buffer_internal",
        "//intrinsic_sdk/intrinsic/middleware/buffers:immutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers/allocators:heap_buffer_allocator",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/base:no_destructor",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_nlohmann_json//:json",
        "@zenoh-c",
        "@zenoh-cpp",
    ],
)

cc_library(
    name = "imw_zenoh_shm_buffer",
    srcs = ["imw_zenoh_shm_buffer.cc"],
    hdrs = ["imw_zenoh_shm_buffer.h"],
    visibility = [
        "//intrinsic_sdk/intrinsic/middleware:__subpackages__",
    ],
    deps = [
        "//intrinsic_sdk/intrinsic/middleware/buffers:buffer_internal",
        "//intrinsic_sdk/intrinsic/middleware/buffers:immutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "@zenoh-c",
    ],
)

exports_files([
    "config/zenoh_router_config.json5",
    "config/zenoh_peer_config.json5",
])
