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

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "buffer_allocator",
    hdrs = [
        "buffer_allocator.h",
    ],
    deps = [
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "@abseil-cpp//absl/status:statusor",
    ],
)

cc_library(
    name = "heap_buffer_allocator",
    srcs = [
        "heap_buffer_allocator.cc",
    ],
    hdrs = [
        "heap_buffer_allocator.h",
    ],
    deps = [
        ":buffer_allocator",
        "//intrinsic_sdk/intrinsic/middleware/buffers:buffer_internal",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
    ],
)

cc_library(
    name = "pooled_heap_buffer_allocator",
    srcs = [
        "pooled_heap_buffer_allocator.cc",
    ],
    hdrs = [
        "pooled_heap_buffer_allocator.h",
    ],
    deps = [
        ":buffer_allocator",
        ":heap_buffer_allocator",
        "//intrinsic_sdk/intrinsic/middleware/buffers:buffer_internal",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "@abseil-cpp//absl/base:config",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
    ],
)
