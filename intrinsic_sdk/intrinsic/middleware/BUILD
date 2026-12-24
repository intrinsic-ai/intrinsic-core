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

exports_files([
    "zenohd_config.json5",
    "imw.h",
])

cc_library(
    name = "imw_interface",
    srcs = [],
    hdrs = [
        "imw.h",
    ],
    visibility = ["//visibility:public"],
    deps = [
        "//intrinsic_sdk/intrinsic/middleware/buffers:immutable_buffer",
        "//intrinsic_sdk/intrinsic/middleware/buffers:mutable_buffer",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
    ],
)
