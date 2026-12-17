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
    name = "type_conversion",
    srcs = ["type_conversion.cc"],
    hdrs = ["type_conversion.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util/status:status_builder",
        "@abseil-cpp//absl/status:statusor",
        "@gz-math",
    ],
)

cc_library(
    name = "gz_topic_constants",
    hdrs = ["gz_topic_constants.h"],
)

cc_library(
    name = "gz_transport_env",
    srcs = ["gz_transport_env.cc"],
    hdrs = ["gz_transport_env.h"],
    visibility = [
        "//intrinsic_sdk/intrinsic/simulation/gazebo:__subpackages__",
        "//intrinsic_simulation/intrinsic/simulation/gazebo:__pkg__",
    ],
    deps = [
        "//intrinsic_sdk/intrinsic/platform/pubsub/zenoh_util:zenoh_config",
        "//intrinsic_sdk/intrinsic/platform/pubsub/zenoh_util:zenoh_helpers",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings:str_format",
    ],
)
