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

# For libraries and services covering the installation of assets.  Initial
# design was detailed in go/intrinsic-asset-install.

load("//intrinsic_sdk/bazel:go_macros.bzl", "go_library")

go_library(
    name = "gather",
    srcs = ["gather.go"],
    importpath = "intrinsic/assets/install/gather",
    visibility = [
        "//intrinsic/assets/deploy:__pkg__",
        "//intrinsic/kubernetes/workcell_spec:__pkg__",
    ],
    deps = [
        ":localconv",
        "//intrinsic/assets/catalog/proto/v1:asset_catalog_internal_go_proto",
        "//intrinsic/assets/conversion:runtime",
        "//intrinsic/assets/proto:installation_origin_go_proto",
        "//intrinsic/resources/catalog/proto:resource_catalog_internal_go_proto",
        "//intrinsic/resources/proto:resource_type_go_proto",
        "//intrinsic/resources/proto:resource_type_runtime_go_proto",
        "//intrinsic/util/go:xiter",
        "//intrinsic_sdk/intrinsic/assets:idutils",
        "//intrinsic_sdk/intrinsic/assets:typeutils",
        "//intrinsic_sdk/intrinsic/assets:viewutils",
        "//intrinsic_sdk/intrinsic/kubernetes/acl:clientcontext",
        "//intrinsic_sdk/intrinsic/solution_versions/proto/v1:solution_version_service_go_proto",
        "@com_github_golang_glog//:go_default_library",
        "@intrinsic_apis//intrinsic/assets/catalog/proto/v1:asset_catalog_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_type_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:view_go_proto",
        "@intrinsic_apis//intrinsic/config/proto:application_go_proto",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
    ],
)

go_library(
    name = "references",
    srcs = ["references.go"],
    importpath = "intrinsic/assets/install/references",
    deps = [
        ":gather",
        ":localconv",
        "//intrinsic/assets:orderedmap",
        "//intrinsic/assets/catalog/proto/v1:asset_catalog_internal_go_proto",
        "//intrinsic/assets/conversion:runtime",
        "//intrinsic/assets/dependencies:traversal",
        "//intrinsic/resources/proto:resource_type_runtime_go_proto",
        "//intrinsic_sdk/intrinsic/assets:idutils",
        "@intrinsic_apis//intrinsic/assets/proto:asset_type_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:dependency_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:processed_asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_go_proto",
    ],
)

go_library(
    name = "localconv",
    srcs = ["localconv.go"],
    importpath = "intrinsic/assets/install/localconv",
    visibility = [
        "//intrinsic/kubernetes/workcell_spec:__pkg__",
        "//intrinsic/resources:__pkg__",
        "//intrinsic_sdk/intrinsic/assets:__pkg__",
    ],
    deps = [
        "//intrinsic/assets/conversion:runtime",
        "//intrinsic/assets/proto:installation_origin_go_proto",
        "//intrinsic/resources/proto:resource_type_go_proto",
        "//intrinsic/resources/proto:resource_type_runtime_go_proto",
        "//intrinsic_sdk/intrinsic/assets:idutils",
        "//intrinsic_sdk/intrinsic/assets:metadatautils",
        "@intrinsic_apis//intrinsic/assets/catalog/proto/v1:asset_catalog_go_proto",
        "@intrinsic_apis//intrinsic/assets/data/proto/v1:data_asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/processes/proto:process_asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_tag_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_type_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:documentation_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:vendor_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:processed_asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/scene_objects/proto:scene_object_manifest_go_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto:service_manifest_go_proto",
        "@intrinsic_apis//intrinsic/config/proto:application_go_proto",
        "@intrinsic_apis//intrinsic/kubernetes/workcell_spec/proto:image_go_proto",
        "@intrinsic_apis//intrinsic/resources/proto:resource_permissions_go_proto",
        "@intrinsic_apis//intrinsic/resources/proto:resource_service_definition_go_proto",
        "@intrinsic_apis//intrinsic/skills/proto:processed_skill_manifest_go_proto",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
        "@org_golang_google_protobuf//proto",
    ],
)

go_library(
    name = "installedassetsservice",
    srcs = ["installed_assets_service.go"],
    importpath = "intrinsic/assets/install/installedassetsservice",
    visibility = ["//intrinsic/kubernetes/workcell_spec:__pkg__"],
    deps = [
        ":gather",
        ":localconv",
        ":references",
        ":transaction",
        "//intrinsic/assets:orderedmap",
        "//intrinsic/assets/catalog/proto/v1:asset_catalog_internal_go_proto",
        "//intrinsic/assets/conversion:runtime",
        "//intrinsic/assets/dependencies:graph",
        "//intrinsic/assets/dependencies:runtimegraph",
        "//intrinsic/assets/deploy:privileges",
        "//intrinsic/assets/deploy:render",
        "//intrinsic/assets/proto:installation_origin_go_proto",
        "//intrinsic/resources:resourcefix",
        "//intrinsic/resources:resourcevalidate",
        "//intrinsic/resources/catalog/proto:resource_catalog_internal_go_proto",
        "//intrinsic/resources/proto:resource_type_runtime_go_proto",
        "//intrinsic/resources/service:resourcereader",
        "//intrinsic/resources/service:resourceregistryutil",
        "//intrinsic/resources/service:resourcetyperuntime",
        "//intrinsic/storage/hot_shared_state/proto:application_service_go_proto",
        "//intrinsic/util/pagination:pagetoken",
        "//intrinsic_runtime/intrinsic/longrunning/go:operations",
        "//intrinsic_sdk/intrinsic/assets:idutils",
        "//intrinsic_sdk/intrinsic/assets:interfaceutils",
        "//intrinsic_sdk/intrinsic/assets:typeutils",
        "//intrinsic_sdk/intrinsic/assets:viewutils",
        "//intrinsic_sdk/intrinsic/assets/data:datavalidate",
        "//intrinsic_sdk/intrinsic/assets/errors:report",
        "//intrinsic_sdk/intrinsic/assets/scene_objects:sceneobjectvalidate",
        "//intrinsic_sdk/intrinsic/assets/services:servicevalidate",
        "//intrinsic_sdk/intrinsic/assets/solutions:solutionvalidate",
        "//intrinsic_sdk/intrinsic/kubernetes/acl:clientcontext",
        "//intrinsic_sdk/intrinsic/solution_versions/proto/v1:solution_version_service_go_proto",
        "//intrinsic_sdk/intrinsic/util/grpc:statusutil",
        "//intrinsic_sdk/intrinsic/util/proto:fieldbehavior",
        "//intrinsic_sdk/intrinsic/util/proto:names",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_go_proto",
        "@com_github_golang_glog//:go_default_library",
        "@com_google_cloud_go_longrunning//autogen/longrunningpb",
        "@intrinsic_apis//intrinsic/assets/proto:asset_tag_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_type_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:id_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:metadata_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto:view_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:asset_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:search_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:solution_validation_policy_go_proto",
        "@intrinsic_apis//intrinsic/config/proto:application_go_proto",
        "@intrinsic_apis//intrinsic/config/proto:resource_set_go_proto",
        "@intrinsic_apis//intrinsic/kubernetes/workcell_spec/proto:transfer_go_proto",
        "@intrinsic_apis//intrinsic/storage/content_addressable_storage/proto:cas_service_go_proto",
        "@intrinsic_apis//intrinsic/util/status:extended_status_go_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_updates_go_proto",
        "@io_opencensus_go//trace:go_default_library",
        "@org_golang_google_grpc//codes:go_default_library",
        "@org_golang_google_grpc//status:go_default_library",
        "@org_golang_google_protobuf//proto",
        "@org_golang_google_protobuf//types/known/emptypb",
    ],
)

go_library(
    name = "transaction",
    srcs = ["transaction.go"],
    importpath = "intrinsic/assets/install/transaction",
    deps = [
        "@com_github_golang_glog//:go_default_library",
        "@org_golang_x_sync//errgroup:go_default_library",
    ],
)
