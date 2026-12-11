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
    name = "tcmalloc_background_actions",
    srcs = ["tcmalloc_background_actions.cc"],
    hdrs = ["tcmalloc_background_actions.h"],
    tags = ["clang-tidy"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/thread",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
        "@tcmalloc//tcmalloc:malloc_extension",
    ],
)
