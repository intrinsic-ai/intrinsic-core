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

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "key_validation",
    srcs = ["key_validation.cc"],
    hdrs = ["key_validation.h"],
    visibility = ["//intrinsic_sdk/intrinsic/platform/pubsub/kvstore/v1:__pkg__"],
    deps = [
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "validation",
    srcs = ["validation.cc"],
    hdrs = ["validation.h"],
    deps = [
        ":key_validation",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@intrinsic_apis//intrinsic/platform/pubsub:storage_location_cc_proto",
    ],
)

cc_library(
    name = "kvstore",
    srcs = ["kvstore.cc"],
    hdrs = [
        "kvstore.h",
        "store_backend.h",
    ],
    deps = [
        ":key_validation",
        "//intrinsic_sdk/intrinsic/middleware/buffers:buffer_factory",
        "//intrinsic_sdk/intrinsic/middleware/buffers:immutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers/allocators:buffer_allocator",
        "//intrinsic_sdk/intrinsic/middleware/buffers/allocators:heap_buffer_allocator",
        "//intrinsic_sdk/intrinsic/platform/pubsub",
        "//intrinsic_sdk/intrinsic/platform/pubsub:kvstore",
        "//intrinsic_sdk/intrinsic/platform/pubsub:pubsub_callbacks",
        "//intrinsic_sdk/intrinsic/platform/pubsub:subscription",
        "//intrinsic_sdk/intrinsic/platform/pubsub:topic_config",
        "//intrinsic_sdk/intrinsic/platform/pubsub:zenoh_pubsub_data",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/time:deadline_timeout",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/functional:function_ref",
        "@abseil-cpp//absl/functional:overload",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/platform/common/proto:workcell_info_cc_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub:storage_location_cc_proto",
    ],
)
