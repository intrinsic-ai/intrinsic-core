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

load("//bazel:cc_macros.bzl", "cc_binary", "cc_library")
load(
    "//intrinsic_sdk/intrinsic/util/proto/build_defs:descriptor_set.bzl",
    "proto_source_code_info_transitive_descriptor_set",
)
load("//intrinsic_sdk/intrinsic/util/proto/build_defs:proto_data.bzl", "proto_data")
load("//intrinsic_sdk/bazel:cc_oci_image.bzl", "cc_oci_image")
load(":well_known_proto_targets.bzl", "WELL_KNOWN_PROTO_TARGETS")

proto_source_code_info_transitive_descriptor_set(
    name = "well_known_types",
    deps = WELL_KNOWN_PROTO_TARGETS,
)

proto_data(
    name = "status_specs_message",
    src = "proto_builder.status_specs.pbtxt",
    proto_deps = [
        "@intrinsic_apis//intrinsic/assets/proto:status_spec_proto",
    ],
    proto_name = "intrinsic_proto.assets.StatusSpecs",
)

cc_library(
    name = "extended_status_codes",
    hdrs = ["extended_status_codes.h"],
)

cc_library(
    name = "descriptor_merge",
    srcs = ["descriptor_merge.cc"],
    hdrs = ["descriptor_merge.h"],
    deps = [
        ":extended_status_codes",
        "//intrinsic/util/proto:descriptor_proto_visitor",
        "//intrinsic_runtime/intrinsic/proto_tools/util:json_name",
        "//intrinsic_sdk/intrinsic/util/proto:descriptor_pools",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_specs",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/container:btree",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/functional:function_ref",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/types:span",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/util/status:extended_status_cc_proto",
    ],
)

cc_library(
    name = "proto_builder_service",
    srcs = ["proto_builder_service.cc"],
    hdrs = ["proto_builder_service.h"],
    data = [
        ":status_specs_message",
        ":well_known_types",
    ],
    deps = [
        ":descriptor_merge",
        "//intrinsic/util/pagination:page_size",
        "//intrinsic/util/pagination:page_token_cc_proto",
        "//intrinsic/util/pagination:page_token_manager",
        "//intrinsic/util/proto:compile_utils",
        "//intrinsic/util/proto:descriptor_proto_visitor",
        "//intrinsic_runtime/intrinsic/proto_tools/util:descriptor_pool_loader",
        "//intrinsic_runtime/intrinsic/proto_tools/util:json_name",
        "//intrinsic_sdk/intrinsic/assets:id_utils",
        "//intrinsic_sdk/intrinsic/util:log_lines",
        "//intrinsic_sdk/intrinsic/util/grpc",
        "//intrinsic_sdk/intrinsic/util/proto:descriptor_pools",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_conversion_grpc",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_macros_grpc",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "//intrinsic_sdk/intrinsic/util/time:clock",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:btree",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/functional:any_invocable",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_protobuf//:differencer",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/assets/proto:asset_type_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:view_cc_proto",
        "@intrinsic_apis//intrinsic/executive/proto:proto_builder_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/executive/proto:proto_builder_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:processed_skill_manifest_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_manifest_cc_proto",
    ],
)

cc_binary(
    name = "proto_builder",
    srcs = ["proto_builder_main.cc"],
    deps = [
        ":extended_status_codes",
        ":proto_builder_service",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_sdk/intrinsic/connect/cc/grpc:channel",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/status:status_specs",
        "//intrinsic_sdk/intrinsic/util/time:clock",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_github_grpc_grpc//:grpc_security_base",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_cc_grpc_proto",
    ],
)

cc_oci_image(
    name = "proto-builder-image",
    binary = ":proto_builder",
    data_path = "/",
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)
