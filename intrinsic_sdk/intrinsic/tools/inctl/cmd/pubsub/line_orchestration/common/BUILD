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

load("//intrinsic_sdk/bazel:go_macros.bzl", "go_library")

package(default_visibility = ["//visibility:public"])

go_library(
    name = "common",
    srcs = [
        "cmd_runner_base.go",
        "command_line_utils.go",
        "common_errors.go",
        "endpoint_utils.go",
        "service_installing_cmd_runner.go",
    ],
    importpath = "intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common",
    deps = [
        "//intrinsic_sdk/intrinsic/assets:clientutils",
        "//intrinsic_sdk/intrinsic/assets:cmdutils",
        "//intrinsic_sdk/intrinsic/assets:idutils",
        "//intrinsic_sdk/intrinsic/platform/pubsub/connect/common:line_id_utils",
        "//intrinsic_sdk/intrinsic/tools/inctl/cmd/pubsub:long_running_operation_utils",
        "@com_google_cloud_go_longrunning//autogen/longrunningpb",
        "@intrinsic_apis//intrinsic/assets/catalog/proto/v1:asset_catalog_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_deployment_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:view_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:asset_instances_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:endpoint_spec_go_proto",
        "@org_golang_google_grpc//:go_default_library",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//credentials/insecure:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
        "@org_golang_google_protobuf//proto",
        "@org_golang_google_protobuf//types/known/anypb",
    ],
)

go_library(
    name = "line_config_utils",
    srcs = ["line_config_utils.go"],
    importpath = "intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common/line_config_utils",
    deps = [
        ":common",
        "//intrinsic_sdk/intrinsic/platform/pubsub/connect/common:line_id_utils",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/cloud/proto/line_configuration_storage/v1:line_configuration_storage_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:endpoint_spec_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:line_configuration_go_proto",
        "@org_golang_google_grpc//:go_default_library",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
    ],
)

go_library(
    name = "service_deletion_utils",
    srcs = [
        "service_deletion_utils.go",
    ],
    importpath = "intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common/service_deletion_utils",
    deps = [
        ":common",
        "@intrinsic_apis//intrinsic/platform/pubsub/cloud_router_provisioner/v1:provisioner_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:line_configuration_go_proto",
        "@org_golang_google_grpc//:go_default_library",
    ],
)
