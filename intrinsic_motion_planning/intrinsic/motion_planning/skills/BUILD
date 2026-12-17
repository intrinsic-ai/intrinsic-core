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
load("//bazel:cc_macros.bzl", "cc_library", "cc_test")
load("//bazel:protos.bzl", "proto_library")
load("//bazel:python.bzl", "py_library", "py_test")
load("//intrinsic_sdk/intrinsic/skills/build_defs:skill.bzl", "cc_skill", "py_skill", "skill_manifest")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

# uncomment when preplan_motion_go_proto is needed
# gazelle:exclude preplan_motion.proto

# Skills for motion planning.

package(default_visibility = [
    "//visibility:public",
])

cc_library(
    name = "motion_planning_util",
    srcs = ["motion_planning_util.cc"],
    hdrs = ["motion_planning_util.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/proto:eigen_conversion",
        "//intrinsic_kinematics/intrinsic/kinematics/types:cartesian_limits",
        "//intrinsic_motion_planning/intrinsic/motion_planning/proto/v1:motion_planner_service_cc_proto",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:robot_specification_cc_proto",
    ],
)

cc_library(
    name = "motion_planning_error_util",
    srcs = ["motion_planning_error_util.cc"],
    hdrs = ["motion_planning_error_util.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/proto:eigen_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/util:eigen",
        "//intrinsic_sdk/intrinsic/util/status:get_extended_status",
        "//intrinsic_sdk/intrinsic/util/status:status_builder",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:cord",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@intrinsic_apis//intrinsic/icon/proto:joint_space_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:point_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:pose_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:quaternion_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:geometric_constraints_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planning_error_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
    ],
)

proto_library(
    name = "move_robot_proto",
    srcs = ["move_robot.proto"],
    # keep
    strip_import_prefix = "/intrinsic_motion_planning",
    visibility = [
        ":__pkg__",
        "//intrinsic:public_asset_users",
        "//intrinsic/manipulation/skills:__pkg__",
        "//intrinsic/skills/apps:__pkg__",
        "//intrinsic/skills/apps/icon2:__pkg__",
    ],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto:joint_space_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:condition_types_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:motion_event_types_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:geometric_constraints_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_blending_parameter_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_events_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planner_config_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planning_limits_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_checker_config_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_settings_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ] + [],
)

cc_proto_library(
    name = "move_robot_cc_proto",
    visibility = [
        ":__pkg__",
        "//intrinsic/manipulation/skills:__pkg__",
        "//intrinsic/skills/apps:__pkg__",
        "//intrinsic/skills/apps/icon2:__pkg__",
        "//intrinsic_perception/intrinsic/perception/skills/calibration:__pkg__",
    ],
    deps = [":move_robot_proto"],
)

go_proto_library(
    name = "move_robot_go_proto",
    importpath = "intrinsic/motion_planning/skills/move_robot_go_proto",
    proto = ":move_robot_proto",
    visibility = [
        "//intrinsic/logging:__subpackages__",
        "//intrinsic_sdk/intrinsic/logging:__subpackages__",
    ],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_go_proto",
        "@intrinsic_apis//intrinsic/icon/proto:joint_space_go_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:condition_types_go_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_go_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:motion_event_types_go_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_go_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:geometric_constraints_go_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_blending_parameter_go_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_events_go_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planner_config_go_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planning_limits_go_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_checker_config_go_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_settings_go_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_go_proto",
    ] + [],
)

py_proto_library(
    name = "move_robot_py_pb2",
    deps = [":move_robot_proto"],
)

# keep
proto_library(
    name = "preplan_motion_proto",
    srcs = ["preplan_motion.proto"],
    strip_import_prefix = "/intrinsic_motion_planning",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic/manipulation/skills:__subpackages__",
    ],
    deps = [
        ":move_robot_proto",
        "//intrinsic/skills/apps:attach_object_to_robot_proto",
        "//intrinsic/skills/apps:detach_object_proto",
        "//intrinsic/skills/apps:update_world_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ],
)

cc_proto_library(
    name = "preplan_motion_cc_proto",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic/manipulation/skills:__subpackages__",
    ],
    deps = [
        ":preplan_motion_proto",
    ],
)

cc_library(
    name = "preplan_motion",
    srcs = ["preplan_motion.cc"],
    hdrs = ["preplan_motion.h"],
    visibility = [
        "//intrinsic/manipulation/skills:__subpackages__",
    ],
    deps = [
        ":move_robot",
        ":preplan_motion_cc_proto",
        "//intrinsic/skills/apps:attach_object_to_robot",
        "//intrinsic/skills/apps:attach_object_to_robot_cc_proto",
        "//intrinsic/skills/apps:detach_object",
        "//intrinsic/skills/apps:detach_object_cc_proto",
        "//intrinsic/skills/apps:update_world_cc_proto",
        "//intrinsic/stats:scoped_span",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/proto/v1:motion_planner_service_cc_grpc_proto",
        "//intrinsic_motion_planning/intrinsic/motion_planning/proto/v1:motion_planner_service_cc_proto",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_asset_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service/debug:timing_debug_logger",
        "//intrinsic_sdk/intrinsic/assets/dependencies:cached_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/connect/cc/grpc:channel",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/motion_planning:motion_planner_client",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface_utils",
        "//intrinsic_sdk/intrinsic/util:eigen",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/util:object_reference_utils",
        "@abseil-cpp//absl/base:no_destructor",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_service_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_updates_cc_proto",
    ],
)

cc_test(
    name = "preplan_motion_test",
    srcs = ["preplan_motion_test.cc"],
    data = [
        ":preplan_motion_manifest",
        "//intrinsic_runtime/intrinsic/world/test_data:4_robots_cube_world",
    ],
    deps = [
        ":move_robot_cc_proto",
        ":preplan_motion",
        ":preplan_motion_cc_proto",
        "//intrinsic/skills/apps:attach_object_to_robot_cc_proto",
        "//intrinsic/skills/apps:detach_object_cc_proto",
        "//intrinsic/skills/apps:update_world_cc_proto",
        "//intrinsic/world",
        "//intrinsic/world/objects/test:object_world_test_utils",
        "//intrinsic_control/intrinsic/icon/cc_client/testing:channel_fake",
        "//intrinsic_control/intrinsic/icon/cc_client/testing:rtcl_controller_channel_fake",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_asset_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_in_process",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_proxy",
        "//intrinsic_runtime/intrinsic/world/service/test:world_service_fake",
        "//intrinsic_sdk/intrinsic/assets:interface_utils",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:fake_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/scene/gzfile",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/testing:skill_test_utils_cc",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_ids",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_grpc_proto",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/log:scoped_mock_log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/assets/proto:id_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:types_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:quaternion_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_manifest_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_service_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_updates_cc_proto",
    ],
)

skill_manifest(
    name = "preplan_motion_manifest",
    src = "preplan_motion_manifest.textproto",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":preplan_motion_proto",
    ],
)

cc_skill(
    name = "preplan_motion_skill",
    manifest = ":preplan_motion_manifest",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":preplan_motion",
        ":preplan_motion_cc_proto",
    ],
)

cc_library(
    name = "move_robot",
    srcs = ["move_robot.cc"],
    hdrs = ["move_robot.h"],
    visibility = ["//intrinsic/skills/apps/icon2:__pkg__"],
    deps = [
        ":motion_planning_error_util",
        ":motion_planning_util",
        ":move_robot_cc_proto",
        ":move_robot_util",
        "//intrinsic/logging:log_item_builder",
        "//intrinsic/stats:scoped_span",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_control/intrinsic/icon/proto:joint_state_conversion",
        "//intrinsic_control/intrinsic/icon/utils:arm_utils",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_kinematics/intrinsic/kinematics/types:cartesian_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:check_cartesian_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:check_joint_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits_xd",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_state",
        "//intrinsic_kinematics/intrinsic/kinematics/types:to_string",
        "//intrinsic_motion_planning/intrinsic/motion_planning:trajectory_execution_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/path_planning:path_planner_definitions",
        "//intrinsic_motion_planning/intrinsic/motion_planning/proto/v1:motion_planner_service_cc_grpc_proto",
        "//intrinsic_motion_planning/intrinsic/motion_planning/proto/v1:motion_planner_service_cc_proto",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_asset_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service/debug:timing_debug_logger",
        "//intrinsic_sdk/intrinsic/assets/dependencies:cached_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/logging:data_logger_client",
        "//intrinsic_sdk/intrinsic/motion_planning:motion_planner_client",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_data",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_utils",
        "//intrinsic_sdk/intrinsic/util:eigen",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/objects:kinematic_object",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/util:object_reference_utils",
        "@abseil-cpp//absl/base:no_destructor",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/time",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:generic_part_config_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:joint_space_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:condition_types_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:quaternion_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:geometric_constraints_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_blending_parameter_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_events_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planning_limits_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_specification_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_service_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skills_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_settings_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_updates_cc_proto",
    ] + [],
)

cc_test(
    name = "move_robot_test",
    timeout = "moderate",
    srcs = ["move_robot_test.cc"],
    data = [
        ":move_robot_manifest",
        "//intrinsic_runtime/intrinsic/world/test_data:4_robots_cube_world",
    ],
    flaky = 1,
    shard_count = 10,
    tags = [
        "nomsan",
    ],
    deps = [
        ":move_robot",
        ":move_robot_cc_proto",
        "//intrinsic/skills/apps/testing:test_world",
        "//intrinsic/skills/internal:skill_service_client",
        "//intrinsic/world",
        "//intrinsic/world:entity",
        "//intrinsic/world:grouping",
        "//intrinsic/world/objects/test:object_world_test_utils",
        "//intrinsic_control/intrinsic/icon/actions:adio_info",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_tracking_action_info",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/cc_client:condition",
        "//intrinsic_control/intrinsic/icon/cc_client:state_variable_path",
        "//intrinsic_control/intrinsic/icon/cc_client/testing:channel_fake",
        "//intrinsic_control/intrinsic/icon/cc_client/testing:rtcl_controller_channel_fake",
        "//intrinsic_control/intrinsic/icon/cc_client/testing:rtcl_controller_fake_session",
        "//intrinsic_control/intrinsic/icon/common:builtins",
        "//intrinsic_control/intrinsic/icon/common:id_types",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_control/intrinsic/icon/skills:update_robot_joint_positions_cc_proto",
        "//intrinsic_kinematics/intrinsic/kinematics/types:cartesian_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits_matcher",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits_xd",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_asset_utils",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_in_process",
        "//intrinsic_motion_planning/intrinsic/motion_planning/service:motion_planner_service_proxy",
        "//intrinsic_runtime/intrinsic/world/service/test:world_service_fake",
        "//intrinsic_sdk/intrinsic/assets:interface_utils",
        "//intrinsic_sdk/intrinsic/assets/dependencies:channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/dependencies:fake_channel_factory_cc",
        "//intrinsic_sdk/intrinsic/assets/testing:id_test_utils",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_data",
        "//intrinsic_sdk/intrinsic/skills/cc:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/testing:skill_test_utils_cc",
        "//intrinsic_sdk/intrinsic/util:eigen",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "//intrinsic_sdk/intrinsic/util/proto:type_url",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/world:entity_id",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_client",
        "//intrinsic_sdk/intrinsic/world/objects:object_world_ids",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_cc_grpc_proto",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/log:scoped_mock_log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:cord",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@com_google_protobuf//:differencer",
        "@intrinsic_apis//intrinsic/assets/proto:id_cc_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:generic_part_config_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:io_block_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:motion_event_types_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:service_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:types_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_events_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_manifest_cc_proto",
        "@intrinsic_apis//intrinsic/skills/proto:skill_service_cc_proto",
    ] + [],
)

cc_skill(
    name = "move_robot_skill",
    manifest = ":move_robot_manifest",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
        "//intrinsic/skills/apps:__pkg__",
        "//intrinsic/skills/apps/icon2:__pkg__",
    ],
    deps = [
        ":move_robot",
        ":move_robot_cc_proto",
    ],
)

cc_library(
    name = "move_robot_util",
    srcs = ["move_robot_util.cc"],
    hdrs = ["move_robot_util.h"],
    deps = [
        ":move_robot_cc_proto",
        "//intrinsic_control/intrinsic/icon/cc_client:state_variable_path",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@com_google_protobuf//:protobuf",
        "@intrinsic_apis//intrinsic/icon/proto:joint_space_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:condition_types_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:pose_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:quaternion_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:geometric_constraints_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_blending_parameter_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_events_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_planning_limits_cc_proto",
        "@intrinsic_apis//intrinsic/motion_planning/proto/v1:motion_specification_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:collision_settings_cc_proto",
    ],
)

skill_manifest(
    name = "move_robot_manifest",
    src = "move_robot_manifest.textproto",
    visibility = ["//intrinsic_perception/intrinsic/perception/skills/calibration:__pkg__"],
    deps = [
        ":move_robot_proto",
    ],
)

proto_library(
    name = "clear_motion_planner_service_cache_proto",
    srcs = ["clear_motion_planner_service_cache.proto"],
    # keep
    strip_import_prefix = "/intrinsic_motion_planning",
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
    ],
)

py_proto_library(
    name = "clear_motion_planner_service_cache_py_pb2",
    deps = [
        ":clear_motion_planner_service_cache_proto",
    ],
)

go_proto_library(
    name = "clear_motion_planner_service_cache_go_proto",
    importpath = "intrinsic/motion_planning/skills/clear_motion_planner_service_cache_go_proto",
    proto = ":clear_motion_planner_service_cache_proto",
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_go_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_go_proto",
    ],
)

cc_proto_library(
    name = "clear_motion_planner_service_cache_cc_proto",
    deps = [
        ":clear_motion_planner_service_cache_proto",
    ],
)

skill_manifest(
    name = "clear_motion_planner_service_cache_manifest",
    src = "clear_motion_planner_service_cache_manifest.textproto",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":clear_motion_planner_service_cache_proto",
    ],
)

py_library(
    name = "clear_motion_planner_service_cache",
    srcs = ["clear_motion_planner_service_cache.py"],
    deps = [
        ":clear_motion_planner_service_cache_py_pb2",
        "//intrinsic_sdk/intrinsic/motion_planning:motion_planner_client_py",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface_utils",
        "//intrinsic_sdk/intrinsic/util:decorators",
        "@com_google_absl_py//absl/logging",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_py_pb2",
    ],
)

py_skill(
    name = "clear_motion_planner_service_cache_skill",
    manifest = ":clear_motion_planner_service_cache_manifest",
    visibility = [
        "//intrinsic:public_asset_users",
        "//intrinsic:release_tooling",
    ],
    deps = [
        ":clear_motion_planner_service_cache",
        ":clear_motion_planner_service_cache_py_pb2",
    ],
)

py_test(
    name = "clear_motion_planner_service_cache_test",
    srcs = ["clear_motion_planner_service_cache_test.py"],
    data = [
        ":clear_motion_planner_service_cache_manifest",
    ],
    deps = [
        ":clear_motion_planner_service_cache",
        ":clear_motion_planner_service_cache_py_pb2",
        "//intrinsic_sdk/intrinsic/motion_planning:motion_planner_client_py",
        "//intrinsic_sdk/intrinsic/skills/internal:preview_context_impl_py",
        "//intrinsic_sdk/intrinsic/skills/testing:skill_test_utils",
        "@com_github_grpc_grpc//src/python/grpcio/grpc:grpcio",
        "@com_google_absl_py//absl/logging",
        "@com_google_absl_py//absl/testing:absltest",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_py_pb2",
        "@rules_python//python/runfiles",
    ],
)
