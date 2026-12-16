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

# These protos describe all user-accessible configuration of an Intrinsic application.
#
# See go/intrinsic-workcell-ppr for more details.

load("@com_google_protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@com_google_protobuf//bazel:py_proto_library.bzl", "py_proto_library")
load("//bazel:protos.bzl", "proto_library")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

package(default_visibility = [
    "//visibility:public",
])

proto_library(
    name = "process_internal_proto",
    srcs = ["process_internal.proto"],
    visibility = ["//visibility:private"],
    deps = [
        "@intrinsic_apis//intrinsic/config/proto:process_proto",
    ],
)

py_proto_library(
    name = "process_internal_py_pb2",
    visibility = ["//visibility:private"],
    deps = [":process_internal_proto"],
)

go_proto_library(
    name = "process_internal_go_proto",
    importpath = "intrinsic/config/proto/process_internal_go_proto",
    protos = [":process_internal_proto"],
    visibility = [
        "//intrinsic/assets/conversion:__pkg__",
        "//intrinsic/config:__pkg__",
    ],
    deps = ["@intrinsic_apis//intrinsic/config/proto:process_go_proto"],
)

proto_library(
    name = "cluster_proto",
    srcs = ["cluster.proto"],
    deps = [
        "@intrinsic_apis//intrinsic/config/proto:application_proto",
        "@intrinsic_apis//intrinsic/config/proto:common_proto",
    ],
)

py_proto_library(
    name = "cluster_py_pb2",
    deps = [":cluster_proto"],
)

cc_proto_library(
    name = "cluster_cc_proto",
    deps = [":cluster_proto"],
)

go_proto_library(
    name = "cluster_go_proto",
    importpath = "intrinsic/config/proto/cluster_go_proto",
    protos = [":cluster_proto"],
    deps = [
        "@intrinsic_apis//intrinsic/config/proto:application_go_proto",
        "@intrinsic_apis//intrinsic/config/proto:common_go_proto",
    ],
)

proto_library(
    name = "any_wrapper_proto",
    srcs = ["any_wrapper.proto"],
    visibility = ["//intrinsic/config:__pkg__"],
)

cc_proto_library(
    name = "any_wrapper_cc_proto",
    visibility = ["//intrinsic/config:__pkg__"],
    deps = [":any_wrapper_proto"],
)

py_proto_library(
    name = "any_wrapper_py_pb2",
    deps = [":any_wrapper_proto"],
)

go_proto_library(
    name = "any_wrapper_go_proto",
    importpath = "intrinsic/config/proto/any_wrapper_go_proto",
    protos = [":any_wrapper_proto"],
    visibility = ["//intrinsic:intrinsic_internal"],
)

proto_library(
    name = "version_proto",
    srcs = ["version.proto"],
)

go_proto_library(
    name = "version_go_proto",
    importpath = "intrinsic/config/proto/version_go_proto",
    protos = [":version_proto"],
)
