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
    name = "hub_service_delete",
    srcs = [
        "hub_service_delete.go",
        "hub_service_delete_runner.go",
    ],
    importpath = "intrinsic/tools/inctl/cmd/pubsub/line_orchestration/hub_service_delete",
    deps = [
        "//intrinsic_sdk/intrinsic/assets:clientutils",
        "//intrinsic_sdk/intrinsic/assets:cmdutils",
        "//intrinsic_sdk/intrinsic/platform/pubsub/connect/common:line_id_utils",
        "//intrinsic_sdk/intrinsic/tools/inctl/auth",
        "//intrinsic_sdk/intrinsic/tools/inctl/cmd/pubsub:pubsub_cmd",
        "//intrinsic_sdk/intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common",
        "//intrinsic_sdk/intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common:line_config_utils",
        "//intrinsic_sdk/intrinsic/tools/inctl/cmd/pubsub/line_orchestration/common:service_deletion_utils",
        "//intrinsic_sdk/intrinsic/tools/inctl/util:agents",
        "@com_github_spf13_cobra//:go_default_library",
        "@com_github_spf13_viper//:go_default_library",
        "@com_google_cloud_go_longrunning//autogen/longrunningpb",
        "@intrinsic_apis//intrinsic/assets/proto:asset_deployment_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:asset_instances_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/cloud_router_provisioner/v1:provisioner_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/cloud/proto/line_configuration_storage/v1:line_configuration_storage_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:endpoint_spec_go_proto",
        "@intrinsic_apis//intrinsic/platform/pubsub/connect/common/proto/line_configuration/v1:line_configuration_go_proto",
        "@org_golang_google_grpc//:go_default_library",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
    ],
)
