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
load("//intrinsic_sdk/bazel:cc_oci_image.bzl", "cc_oci_image")

package(default_visibility = [
    "//visibility:public",
])

filegroup(
    name = "scene_object_import_template",
    srcs = [
        "scene_object_import.yaml",
    ],
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__subpackages__",
    ],
)

cc_library(
    name = "scene_object_edit_service_impl",
    srcs = [
        "scene_object_edit_service_impl.cc",
    ],
    hdrs = [
        "scene_object_and_mutex.h",
        "scene_object_edit_service_impl.h",
    ],
    deps = [
        "//intrinsic/stats:scoped_span",
        "//intrinsic/stats:tracing_utils",
        "//intrinsic/util/proto:pb_hash",
        "//intrinsic_sdk/intrinsic/scene/util:scene_object_updates",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validation",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util:unique_id",
        "//intrinsic_sdk/intrinsic/util/status:status_builder_grpc",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_macros_grpc",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_edit_service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_edit_service_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_updates_cc_proto",
        "@io_opentelemetry_cpp//api",
    ],
)

cc_library(
    name = "scene_file_discovery",
    srcs = ["scene_file_discovery.cc"],
    hdrs = ["scene_file_discovery.h"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/api:file_io",
        "//intrinsic_sdk/intrinsic/scene/usd:scene_object_from_usd",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@or_tools//ortools/base:file",
        "@or_tools//ortools/base:path",
    ],
)

cc_library(
    name = "scene_object_exporter",
    srcs = ["scene_object_exporter.cc"],
    hdrs = ["scene_object_exporter.h"],
    deps = [
        "//intrinsic_runtime/intrinsic/scene/mesh:scene_object_to_glb",
        "//intrinsic_runtime/intrinsic/scene/sdf:scene_object_to_sdf",
        "//intrinsic_runtime/intrinsic/scene/sdf:scene_object_to_zipped_sdf",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_library",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validation",
        "//intrinsic_sdk/intrinsic/util/proto:descriptors",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:export_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)

cc_library(
    name = "scene_object_importer",
    srcs = ["scene_object_importer.cc"],
    hdrs = ["scene_object_importer.h"],
    data = [
        # Required for initializing the USD library.
        "@openusd//:plugin_files",
    ],
    deps = [
        ":generate_import_metadata",
        ":geometry_client_with_cache",
        ":import_cache",
        ":post_process_imported_scene",
        ":scene_file_discovery",
        "//intrinsic/stats:scoped_span",
        "//intrinsic/util/archive:unzip",
        "//intrinsic_runtime/intrinsic/geometry/api:file_io",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_runtime/intrinsic/scene/mesh:scene_object_from_mesh_file",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:imported_scene_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/sdf:scene_object_from_zipped_sdf",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_library",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/scene/proto/v1:scene_object_import_cc_proto",
        "//intrinsic_sdk/intrinsic/scene/sdf:scene_object_from_sdf",
        "//intrinsic_sdk/intrinsic/scene/sdf:sdf_path_resolver",
        "//intrinsic_sdk/intrinsic/scene/usd:scene_object_from_usd",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validate_geo",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validation",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/hash",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
        "@or_tools//ortools/base:file",
        "@or_tools//ortools/base:path",
        "@or_tools//ortools/base:temp_path",
    ] + [],
)

cc_library(
    name = "scene_object_import",
    srcs = ["scene_object_import.cc"],
    hdrs = ["scene_object_import.h"],
    deps = [
        ":geometry_client_with_cache",
        ":scene_object_exporter",
        ":scene_object_importer",
        "//intrinsic/geometry/storage:geometry_service_storage",
        "//intrinsic/kubernetes/acl/cc:client_context",
        "//intrinsic/stats:scoped_span",
        "//intrinsic_runtime/intrinsic/geometry/service:geometry_client",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_scheduler_interface",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operations_proxy",
        "//intrinsic_runtime/intrinsic/scene/instantiation:imported_scene_instantiator_h",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_grpc_proto",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_proto",
        "//intrinsic_sdk/intrinsic/geometry/proto:geometry_service_cc_grpc_proto",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_library",
        "//intrinsic_sdk/intrinsic/scene/proto/v1:scene_object_import_cc_grpc_proto",
        "//intrinsic_sdk/intrinsic/scene/proto/v1:scene_object_import_cc_proto",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_macros_grpc",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/hash",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/log:die_if_null",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_googleapis//google/longrunning:longrunning_cc_proto",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/scene/proto/v1:export_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_export_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_export_cc_proto",
    ] + [],
)

cc_binary(
    name = "scene_object_import_main",
    srcs = ["scene_object_import_main.cc"],
    deps = [
        ":scene_object_import_server",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "scene_object_import_server",
    srcs = ["scene_object_import_server.cc"],
    hdrs = ["scene_object_import_server.h"],
    deps = [
        ":scene_object_edit_service_impl",
        ":scene_object_import",
        "//intrinsic/stats:opencensus",
        "//intrinsic_runtime/intrinsic/longrunning/cc:grpc_operations_proxy",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_scheduler",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operations_proxy",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operations_service_impl",
        "//intrinsic_runtime/intrinsic/longrunning/cc:wrappers",
        "//intrinsic_runtime/intrinsic/scene/instantiation:asset_and_resource_instantiator",
        "//intrinsic_sdk/intrinsic/connect/cc/grpc:channel",
        "//intrinsic_sdk/intrinsic/geometry/proto:geometry_service_cc_grpc_proto",
        "//intrinsic_sdk/intrinsic/scene/usd:utils",
        "//intrinsic_sdk/intrinsic/util/grpc",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_googleapis//google/longrunning:longrunning_cc_grpc",
        "@com_google_googleapis//google/longrunning:longrunning_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:asset_deployment_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/assets/proto:installed_assets_cc_proto",
    ] + [],
)

cc_oci_image(
    name = "scene-object-import-image",
    binary = ":scene_object_import_main",
    data_path = "/",
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)

cc_library(
    name = "geometry_client_with_cache",
    srcs = ["geometry_client_with_cache.cc"],
    hdrs = ["geometry_client_with_cache.h"],
    deps = [
        "//intrinsic/util/proto:pb_hash",
        "//intrinsic_runtime/intrinsic/geometry/service:geometry_client",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_scheduler_interface",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operations_proxy",
        "//intrinsic_sdk/intrinsic/util:lru_cache",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_macros_grpc",
        "//intrinsic_sdk/intrinsic/util/thread",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/hash",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_googleapis//google/longrunning:longrunning_cc_proto",
    ],
)

cc_library(
    name = "post_process_imported_scene",
    srcs = ["post_process_imported_scene.cc"],
    hdrs = ["post_process_imported_scene.h"],
    deps = [
        "//intrinsic/util/proto:pb_hash",
        "//intrinsic_runtime/intrinsic/geometry/compatibility:io",
        "//intrinsic_runtime/intrinsic/longrunning/cc:operation_context",
        "//intrinsic_runtime/intrinsic/scene/processing:scale_imported_scene",
        "//intrinsic_runtime/intrinsic/scene/processing:transform_imported_scene",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:imported_scene_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/service:geometry_client_with_cache",
        "//intrinsic_sdk/intrinsic/geometry/api:apply_material_properties",
        "//intrinsic_sdk/intrinsic/geometry/api:renderable_generation",
        "//intrinsic_sdk/intrinsic/scene/processing:merge_scene_object_links",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/world:geometry_types",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/geometry/processing:pipeline_config_cc_proto",
        "@intrinsic_apis//intrinsic/geometry/proto:geometry_storage_refs_cc_proto",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:geometry_cc_proto",
        "@intrinsic_apis//intrinsic/geometry/proto/v1:material_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)

cc_library(
    name = "generate_import_metadata",
    srcs = ["generate_import_metadata.cc"],
    hdrs = ["generate_import_metadata.h"],
    deps = [
        "//intrinsic_runtime/intrinsic/geometry/api:compute_mesh_stats",
        "//intrinsic_runtime/intrinsic/geometry/api:mesh_stats",
        "//intrinsic_runtime/intrinsic/geometry/internal/conversion_utils:to_epic",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:imported_scene_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_proto",
        "//intrinsic_sdk/intrinsic/geometry/api:apply_transform",
        "//intrinsic_sdk/intrinsic/geometry/api:axis_aligned_bounding_box_3d",
        "//intrinsic_sdk/intrinsic/geometry/api:geometry_options",
        "//intrinsic_sdk/intrinsic/geometry/api:io",
        "//intrinsic_sdk/intrinsic/geometry/storage:geometry_deserializer",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/scene/scene_object:scene_object_view",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world:geometry_types",
        "//intrinsic_sdk/intrinsic/world/component:geometry_component",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@intrinsic_apis//intrinsic/scene/proto/v1:entity_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)

cc_library(
    name = "import_cache",
    srcs = ["import_cache.cc"],
    hdrs = ["import_cache.h"],
    deps = [
        "//intrinsic_runtime/intrinsic/scene/proto/v1:imported_scene_cc_proto",
        "//intrinsic_runtime/intrinsic/scene/proto/v1:scene_object_internal_cc_proto",
        "//intrinsic_sdk/intrinsic/scene/validate:scene_object_validation",
        "//intrinsic_sdk/intrinsic/util:lru_cache",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/synchronization",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_cc_proto",
    ],
)
