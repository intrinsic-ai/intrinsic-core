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
    name = "data_asset_proto",
    srcs = ["data_asset.proto"],
    deps = [
        "@com_google_protobuf//:any_proto",
        "@com_google_protobuf//:descriptor_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_proto",
    ],
)

cc_proto_library(
    name = "data_asset_cc_proto",
    deps = [":data_asset_proto"],
)

go_proto_library(
    name = "data_asset_go_proto",
    importpath = "intrinsic/assets/data/proto/v1/data_asset_go_proto",
    protos = [":data_asset_proto"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:metadata_go_proto",
    ],
)

py_proto_library(
    name = "data_asset_py_pb2",
    deps = [":data_asset_proto"],
)

proto_library(
    name = "referenced_data_proto",
    srcs = ["referenced_data.proto"],
)

cc_proto_library(
    name = "referenced_data_cc_proto",
    deps = [":referenced_data_proto"],
)

go_proto_library(
    name = "referenced_data_go_proto",
    importpath = "intrinsic/assets/data/proto/v1/referenced_data_go_proto",
    protos = [":referenced_data_proto"],
)

py_proto_library(
    name = "referenced_data_py_pb2",
    deps = [":referenced_data_proto"],
)

proto_library(
    name = "data_assets_proto",
    srcs = ["data_assets.proto"],
    deps = [
        ":data_asset_proto",
        ":referenced_data_proto",
        "@com_google_googleapis//google/api:annotations_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_proto",
        "@intrinsic_apis//intrinsic/kubernetes/generator/proto:auth_options_proto",
    ],
)

cc_proto_library(
    name = "data_assets_cc_proto",
    deps = [":data_assets_proto"],
)

cc_grpc_library(
    name = "data_assets_cc_grpc_proto",
    srcs = [":data_assets_proto"],
    generate_mocks = True,
    grpc_only = True,
    deps = [
        ":data_assets_cc_proto",
    ],
)

go_proto_library(
    name = "data_assets_go_proto",
    compilers = [
        "@io_bazel_rules_go//proto:go_grpc_v2",
        "@io_bazel_rules_go//proto:go_proto",
        "@com_github_grpc_ecosystem_grpc_gateway_v2//protoc-gen-grpc-gateway:go_gen_grpc_gateway",
    ],
    importpath = "intrinsic/assets/data/proto/v1/data_assets_go_proto",
    protos = [":data_assets_proto"],
    deps = [
        ":data_asset_go_proto",
        ":referenced_data_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_go_proto",
        "@intrinsic_apis//intrinsic/kubernetes/generator/proto:auth_options_go_proto",
        "@org_golang_google_genproto_googleapis_api//annotations",
    ],
)

py_proto_library(
    name = "data_assets_py_pb2",
    deps = [":data_assets_proto"],
)

py_grpc_library(
    name = "data_assets_py_pb2_grpc",
    srcs = [":data_assets_proto"],
    deps = [":data_assets_py_pb2"],
)

proto_library(
    name = "data_manifest_proto",
    srcs = ["data_manifest.proto"],
    deps = [
        "@com_google_protobuf//:any_proto",
        "@intrinsic_apis//intrinsic/assets/proto:documentation_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_proto",
        "@intrinsic_apis//intrinsic/assets/proto:vendor_proto",
    ],
)

cc_proto_library(
    name = "data_manifest_cc_proto",
    deps = [":data_manifest_proto"],
)

go_proto_library(
    name = "data_manifest_go_proto",
    importpath = "intrinsic/assets/data/proto/v1/data_manifest_go_proto",
    protos = [":data_manifest_proto"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:documentation_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:vendor_go_proto",
    ],
)

py_proto_library(
    name = "data_manifest_py_pb2",
    deps = [":data_manifest_proto"],
)

proto_library(
    name = "referenced_data_struct_proto",
    srcs = ["referenced_data_struct.proto"],
    deps = [":referenced_data_proto"],
)

cc_proto_library(
    name = "referenced_data_struct_cc_proto",
    deps = [":referenced_data_struct_proto"],
)

go_proto_library(
    name = "referenced_data_struct_go_proto",
    importpath = "intrinsic/assets/data/proto/v1/referenced_data_struct_go_proto",
    protos = [":referenced_data_struct_proto"],
    deps = [
        ":referenced_data_go_proto",
    ],
)

py_proto_library(
    name = "referenced_data_struct_py_pb2",
    deps = [":referenced_data_struct_proto"],
)
