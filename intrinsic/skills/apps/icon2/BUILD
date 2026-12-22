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

load("@com_google_protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@com_google_protobuf//bazel:py_proto_library.bzl", "py_proto_library")
load("//bazel:cc_macros.bzl", "cc_library")
load("//bazel:protos.bzl", "proto_library")
load("//intrinsic_sdk/intrinsic/skills/build_defs:skill.bzl", "cc_skill", "skill_manifest")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

proto_library(
    name = "homing_proto",
    srcs = ["homing.proto"],
    visibility = [
        "//intrinsic:public_asset_users",
    ],
    deps = [
        "@com_google_protobuf//:duration_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ],
)

cc_proto_library(
    name = "homing_cc_proto",
    deps = [":homing_proto"],
)

go_proto_library(
    name = "homing_go_proto",
    importpath = "intrinsic/skills/apps/icon2/homing_go_proto",
    protos = [":homing_proto"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_go_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_go_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_go_proto",
    ],
)

skill_manifest(
    name = "homing_manifest",
    src = "homing_manifest.textproto",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [":homing_proto"],
)

cc_library(
    name = "homing",
    srcs = ["homing.cc"],
    hdrs = ["homing.h"],
    deps = [
        ":homing_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:homing_info",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/cc_client:client_utils",
        "//intrinsic_control/intrinsic/icon/cc_client:session",
        "//intrinsic_control/intrinsic/icon/common:id_types",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_control/intrinsic/icon/utils:arm_utils",
        "//intrinsic_sdk/intrinsic/assets/dependencies:cached_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_utils",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/grpc:channel_interface",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/util:object_reference_utils",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/time",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_service_cc_proto",
    ],
)

cc_skill(
    name = "homing_skill",
    manifest = ":homing_manifest",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":homing",
        ":homing_cc_proto",
    ],
)

cc_library(
    name = "apply_force_actions",
    srcs = ["apply_force_actions.cc"],
    hdrs = ["apply_force_actions.h"],
    deps = [
        ":apply_force_actions_cc_proto",
        ":force_primitive_session",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:statemachine_cc_proto",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_sdk/intrinsic/assets/dependencies:cached_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/objects:transform_node",
        "@abseil-cpp//absl/base:nullability",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
    ],
)

proto_library(
    name = "apply_force_actions_proto",
    srcs = ["apply_force_actions.proto"],
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic_control/intrinsic/icon:__subpackages__",
    ],
    deps = [
        "//intrinsic/manipulation/skills/force:contact_stiffness_proto",
        "//intrinsic/manipulation/skills/force:force_skill_params_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:statemachine_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ],
)

py_proto_library(
    name = "apply_force_actions_py_pb2",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic_control/intrinsic/icon:__subpackages__",
    ],
    deps = [":apply_force_actions_proto"],
)

cc_proto_library(
    name = "apply_force_actions_cc_proto",
    deps = [":apply_force_actions_proto"],
)

skill_manifest(
    name = "apply_force_actions_manifest",
    src = "apply_force_actions_manifest.textproto",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [":apply_force_actions_proto"],
)

cc_skill(
    name = "apply_force_actions_skill",
    manifest = ":apply_force_actions_manifest",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":apply_force_actions",
        ":apply_force_actions_cc_proto",
    ],
)

cc_library(
    name = "force_primitive_session",
    srcs = ["force_primitive_session.cc"],
    hdrs = ["force_primitive_session.h"],
    visibility = ["//intrinsic_control/intrinsic/icon/skills:__pkg__"],
    deps = [
        "//intrinsic/manipulation/skills/force:force_skill_params_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/cc_client:client_utils",
        "//intrinsic_control/intrinsic/icon/cc_client:session",
        "//intrinsic_control/intrinsic/icon/cc_client:state_variable_path",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control:state_machine_builder",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:statemachine_cc_proto",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_kinematics/intrinsic/kinematics/types:cartesian_limits",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_utils",
        "//intrinsic_sdk/intrinsic/util/grpc:channel_interface",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_specs",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/objects:transform_node",
        "//intrinsic_sdk/intrinsic/world/util:object_reference_utils",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
    ],
)
