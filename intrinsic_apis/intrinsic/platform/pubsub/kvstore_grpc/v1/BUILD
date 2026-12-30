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

load("@com_github_grpc_grpc//bazel:cc_grpc_library.bzl", "cc_grpc_library")
load("@com_github_grpc_grpc//bazel:python_rules.bzl", "py_grpc_library")
load("@com_google_protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@com_google_protobuf//bazel:proto_library.bzl", "proto_library")
load("@com_google_protobuf//bazel:py_proto_library.bzl", "py_proto_library")
load("@io_bazel_rules_go//proto:def.bzl", "go_proto_library")

package(default_visibility = ["//visibility:public"])

proto_library(
    name = "kvstore_grpc_common_proto",
    srcs = ["kvstore_grpc_common.proto"],
)

cc_proto_library(
    name = "kvstore_grpc_common_cc_proto",
    deps = [":kvstore_grpc_common_proto"],
)

go_proto_library(
    name = "kvstore_grpc_common_go_proto",
    compilers = [
        "@io_bazel_rules_go//proto:go_proto",
    ],
    importpath = "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_common_go_proto",
    protos = [":kvstore_grpc_common_proto"],
)

py_proto_library(
    name = "kvstore_grpc_common_py_pb2",
    deps = [":kvstore_grpc_common_proto"],
)

proto_library(
    name = "kvstore_grpc_onprem_proto",
    srcs = ["kvstore_grpc_onprem.proto"],
    deps = [
        ":kvstore_grpc_common_proto",
        "@com_google_protobuf//:any_proto",
        "@intrinsic_apis//intrinsic/kubernetes/generator/proto:auth_options_proto",
    ],
)

cc_proto_library(
    name = "kvstore_grpc_onprem_cc_proto",
    deps = [":kvstore_grpc_onprem_proto"],
)

cc_grpc_library(
    name = "kvstore_grpc_onprem_cc_grpc_proto",
    srcs = [":kvstore_grpc_onprem_proto"],
    grpc_only = True,
    deps = [":kvstore_grpc_onprem_cc_proto"],
)

go_proto_library(
    name = "kvstore_grpc_onprem_go_proto",
    compilers = [
        "@io_bazel_rules_go//proto:go_grpc_v2",
        "@io_bazel_rules_go//proto:go_proto",
    ],
    importpath = "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem_go_proto",
    protos = [":kvstore_grpc_onprem_proto"],
    deps = [
        ":kvstore_grpc_common_go_proto",
        "@intrinsic_apis//intrinsic/kubernetes/generator/proto:auth_options_go_proto",
    ],
)

py_proto_library(
    name = "kvstore_grpc_onprem_py_pb2",
    deps = [":kvstore_grpc_onprem_proto"],
)

py_grpc_library(
    name = "kvstore_grpc_onprem_py_pb2_grpc",
    srcs = [":kvstore_grpc_onprem_proto"],
    deps = [":kvstore_grpc_onprem_py_pb2"],
)
