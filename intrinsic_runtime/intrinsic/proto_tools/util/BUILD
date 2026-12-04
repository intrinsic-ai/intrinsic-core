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

package(default_visibility = ["//intrinsic_runtime/intrinsic/proto_tools:__subpackages__"])

cc_library(
    name = "descriptor_pool_loader",
    srcs = ["descriptor_pool_loader.cc"],
    hdrs = ["descriptor_pool_loader.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@com_google_protobuf//:protobuf",
        "@or_tools//ortools/base:file",
    ],
)

cc_library(
    name = "json_name",
    srcs = ["json_name.cc"],
    hdrs = ["json_name.h"],
    deps = ["@abseil-cpp//absl/strings"],
)
