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
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_library")

cc_library(
    name = "gzfile",
    srcs = ["gzfile.cc"],
    hdrs = [
        "chunk_entry.h",
        "gzfile.h",
    ],
    visibility = [
        "//intrinsic:intrinsic_internal",
    ],
    deps = [
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/types:optional",
        "@libzip",
        "@or_tools//ortools/base:file",
        "@or_tools//ortools/base:path",
        "@or_tools//ortools/base:strong_int",
    ],
)

go_library(
    name = "gzffile",
    srcs = ["gzffile.go"],
    importpath = "intrinsic/scene/gzfile/gzffile",
    visibility = [
        "//intrinsic_sdk/intrinsic/assets/scene_objects:__pkg__",
        "//intrinsic_sdk/intrinsic/tools/inbuild/cmd/scene_object:__pkg__",
    ],
    deps = [
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_go_proto",
        "@org_golang_google_protobuf//proto",
    ],
)
