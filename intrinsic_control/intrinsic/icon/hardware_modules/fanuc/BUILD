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
load("//bazel:cc_macros.bzl", "cc_binary", "cc_library", "cc_test")
load("//bazel:protos.bzl", "proto_library")
load("//intrinsic_control/intrinsic/icon/hal/bzl:hardware_module_binary.bzl", "hardware_module_binary")
load("//intrinsic_control/intrinsic/icon/hal/bzl:hardware_module_image.bzl", "hardware_module_image")
load("//intrinsic_control/intrinsic/icon/hal/bzl:resources.bzl", "hardware_module_manifest")
load("//intrinsic_control/intrinsic/icon/testing:cc_test_and_malloc_test.bzl", "cc_test_and_malloc_test")
load("//intrinsic_sdk/intrinsic/assets/hardware_devices/build_defs:hardware_device.bzl", "intrinsic_hardware_device")
load("//intrinsic_sdk/intrinsic/assets/scene_objects/build_defs:scene_object.bzl", "intrinsic_scene_object")
load("//intrinsic_sdk/intrinsic/assets/services/build_defs:services.bzl", "intrinsic_service")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

package(default_visibility = ["//visibility:public"])

exports_files(
    srcs = [
        "loopback_hwm_config.textproto",
    ],
)

proto_library(
    name = "fanuc_config_proto",
    srcs = ["fanuc_config.proto"],
    deps = [
        "@com_google_protobuf//:duration_proto",
    ],
)

cc_proto_library(
    name = "fanuc_config_cc_proto",
    deps = [
        ":fanuc_config_proto",
    ],
)

go_proto_library(
    name = "fanuc_config_go_proto",
    importpath = "intrinsic/icon/hardware_modules/fanuc/fanuc_config_go_proto",
    protos = [":fanuc_config_proto"],
)

proto_library(
    name = "fanuc_inspection_proto",
    srcs = ["fanuc_inspection.proto"],
    deps = [
        "@com_google_protobuf//:duration_proto",
        "@com_google_protobuf//:timestamp_proto",
        "@intrinsic_apis//intrinsic/world/proto:robot_payload_proto",
    ],
)

cc_proto_library(
    name = "fanuc_inspection_cc_proto",
    deps = [
        ":fanuc_inspection_proto",
    ],
)

cc_binary(
    name = "read_fanuc_limits",
    srcs = ["read_fanuc_limits.cc"],
    deps = [
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_kinematics/intrinsic/kinematics/types:cartesian_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_runtime/intrinsic/scene/util:scene_object_creation",
        "//intrinsic_sdk/intrinsic/util/grpc:channel",
        "//intrinsic_sdk/intrinsic/util/grpc:connection_params",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/status:status_macros_grpc",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:string_view",
        "@com_github_grpc_grpc//:grpc++",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_proto",
        "@intrinsic_apis//intrinsic/scene/proto/v1:scene_object_updates_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_updates_cc_proto",
        "@intrinsic_apis//intrinsic/world/proto:robot_payload_cc_proto",
        "@or_tools//ortools/base:file",
    ],
)

cc_library(
    name = "fanuc_ftp_client",
    srcs = ["fanuc_ftp_client.cc"],
    hdrs = ["fanuc_ftp_client.h"],
    # Do not use anywhere else than in the FANUC HWM. Functions only tested with the FANUC FTP server.
    visibility = [],
    deps = [
        "//intrinsic_control/intrinsic/icon/utils:tcp_server_client",
        "//intrinsic_sdk/intrinsic/util/status:annotate",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_googlesource_code_re2//:re2",
    ],
)

cc_test(
    name = "fanuc_ftp_client_test",
    srcs = ["fanuc_ftp_client_test.cc"],
    deps = [
        ":fanuc_ftp_client",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_fake_ftp_server",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/types:span",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "opcua_client",
    srcs = [
        "opcua_client.cc",
        "opcua_client_utils.cc",
    ],
    hdrs = [
        "opcua_client.h",
        "opcua_client_utils.h",
    ],
    deps = [
        ":fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_client",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_raii_types",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:inertia_utils",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/robot_payload",
        "//intrinsic_sdk/intrinsic/world/robot_payload:robot_payload_base",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/functional:function_ref",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_googlesource_code_re2//:re2",
        "@intrinsic_apis//intrinsic/icon/proto:safety_status_cc_proto",
        "@open62541",
        "@or_tools//ortools/base:strong_int",
    ],
)

cc_test(
    name = "opcua_client_test",
    srcs = ["opcua_client_test.cc"],
    deps = [
        ":opcua_client",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_opcua_server",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/world/robot_payload",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@open62541",
    ],
)

cc_test(
    name = "opcua_client_utils_test",
    srcs = ["opcua_client_utils_test.cc"],
    deps = [
        ":opcua_client",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/types:span",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_fuzztest//fuzztest",
        "@com_google_fuzztest//fuzztest:init_fuzztest",
        "@com_google_googletest//:gtest",
    ],
)

cc_binary(
    name = "opcua_demo_client",
    srcs = ["opcua_demo_client.cc"],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_verification_and_setup_manager",
        ":opcua_client",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/world/robot_payload",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
    ],
)

cc_binary(
    name = "fanuc_ftp_client_demo",
    srcs = [
        "fanuc_ftp_client_demo.cc",
    ],
    deps = [
        ":fanuc_ftp_client",
        ":fanuc_verification_and_setup_manager",
        "//intrinsic_control/intrinsic/icon/release/portable:init_intrinsic",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/types:span",
    ],
)

cc_library(
    name = "adio_manager_interface",
    hdrs = ["adio_manager_interface.h"],
    deps = [
        ":opcua_client",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "adio_manager_base",
    srcs = ["adio_manager_base.cc"],
    hdrs = ["adio_manager_base.h"],
    deps = [
        ":adio_manager_interface",
        ":fanuc_config_cc_proto",
        ":opcua_client",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_traits",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_utils",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "fanuc_verification_and_setup_manager",
    srcs = [
        "fanuc_verification_and_setup_manager.cc",
    ],
    hdrs = [
        "fanuc_verification_and_setup_manager.h",
    ],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_ftp_client",
        ":opcua_client",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hardware_modules:log_report",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_googlesource_code_re2//:re2",
    ],
)

cc_test(
    name = "fanuc_verification_and_setup_manager_test",
    srcs = ["fanuc_verification_and_setup_manager_test.cc"],
    data = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/data:DIOCFGSV.IO",
    ],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_verification_and_setup_manager",
        ":opcua_client",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_fake_ftp_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_opcua_server",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "fanuc_hardware_module",
    srcs = [
        "fanuc_hardware_module.cc",
    ],
    hdrs = [
        "fanuc_hardware_module.h",
    ],
    deps = [
        ":control_loop_synchronizer",
        ":duration_metrics",
        ":fanuc_config_cc_proto",
        ":fanuc_inspection_cc_proto",
        ":fanuc_verification_and_setup_manager",
        ":fanuc_verification_and_setup_service",
        ":limit_provider_service",
        ":opcua_client",
        "//intrinsic/math/signals:phase_locked_loop",
        "//intrinsic_control/intrinsic/icon/control:realtime_clock_interface",
        "//intrinsic_control/intrinsic/icon/control/algorithms:joint_limit_checker",
        "//intrinsic_control/intrinsic/icon/flatbuffers:flatbuffer_utils",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_traits",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_init_context",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_inspection_cc_proto",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_interface",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_util",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:force_sensor_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:force_torque_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:force_torque_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_limits_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_limits_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:payload_command_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:payload_command_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:payload_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:payload_state_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:robot_payload_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules:joint_position_log_buffer",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_state_machine",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:limit_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:stream_motion_client_factory",
        "//intrinsic_control/intrinsic/icon/interprocess:binary_futex_condition_variable",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:core_time",
        "//intrinsic_control/intrinsic/icon/utils:fixed_str_cat",
        "//intrinsic_control/intrinsic/icon/utils:fixed_string",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "//intrinsic_control/intrinsic/icon/utils:multiple_producer_single_consumer_async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:realtime_guard",
        "//intrinsic_control/intrinsic/icon/utils:realtime_metrics",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_kinematics/intrinsic/kinematics/types:check_joint_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/logging:data_logger_client",
        "//intrinsic_sdk/intrinsic/logging/proto:log_item_cc_proto",
        "//intrinsic_sdk/intrinsic/math/signals:butter_filter2",
        "//intrinsic_sdk/intrinsic/platform/common/buffers:rt_queue",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "//intrinsic_sdk/intrinsic/util/thread:thread_utils",
        "//intrinsic_sdk/intrinsic/world/robot_payload",
        "//intrinsic_sdk/intrinsic/world/robot_payload:robot_payload_base",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:safety_status_cc_proto",
        "@intrinsic_apis//intrinsic/logging/proto:context_cc_proto",
    ],
    alwayslink = 1,
)

cc_test_and_malloc_test(
    name = "fanuc_hardware_module_test",
    srcs = ["fanuc_hardware_module_test.cc"],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_hardware_module",
        ":fanuc_inspection_cc_proto",
        ":fanuc_verification_and_setup_manager",
        ":opcua_client",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/control:mock_realtime_clock",
        "//intrinsic_control/intrinsic/icon/hal:default_hardware_interfaces",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_init_context",
        "//intrinsic_control/intrinsic/icon/hal:icon_state_register",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:force_sensor_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:force_torque_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:icon_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fake_stream_motion_server_factory",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_fake_ftp_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_fake_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_opcua_server",
        "//intrinsic_control/intrinsic/icon/interprocess:binary_futex",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/testing:fake_lockstep_clock",
        "//intrinsic_control/intrinsic/icon/utils:core_time",
        "//intrinsic_control/intrinsic/icon/utils:current_cycle",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_client",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_raii_types",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "//intrinsic_sdk/intrinsic/world/robot_payload",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest",
        "@intrinsic_apis//intrinsic/icon/proto:safety_status_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:matrix_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:point_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:pose_cc_proto",
        "@open62541",
    ],
)

cc_library(
    name = "control_loop_synchronizer",
    srcs = ["control_loop_synchronizer.cc"],
    hdrs = ["control_loop_synchronizer.h"],
    deps = [
        ":duration_metrics",
        "//intrinsic/math/signals:phase_locked_loop",
        "//intrinsic_control/intrinsic/icon/interprocess:binary_futex_condition_variable",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "//intrinsic_sdk/intrinsic/util/thread:thread_utils",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/time",
    ],
)

cc_test(
    name = "control_loop_synchronizer_test",
    srcs = ["control_loop_synchronizer_test.cc"],
    deps = [
        ":control_loop_synchronizer",
        "//intrinsic_control/intrinsic/icon/testing:fake_lockstep_clock",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_sdk/intrinsic/platform/common/buffers:rt_queue",
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_test(
    name = "duration_metrics_test",
    srcs = ["duration_metrics_test.cc"],
    deps = [
        ":duration_metrics",
        "//intrinsic_control/intrinsic/icon/utils:fixed_str_cat",
        "@abseil-cpp//absl/time",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "duration_metrics",
    hdrs = ["duration_metrics.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:fixed_str_cat",
        "//intrinsic_control/intrinsic/icon/utils:fixed_string",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "@abseil-cpp//absl/time",
    ],
)

hardware_module_binary(
    name = "fanuc_hardware_module_main",
    hardware_module_lib = ":fanuc_hardware_module",
)

hardware_module_image(
    name = "fanuc_hardware_module_image",
    extra_files = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/data:DIOCFGSV.IO",
    ],
    hardware_module_binary = "fanuc_hardware_module_main",
)

hardware_module_manifest(
    name = "fanuc_hardware_module_without_geometry_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "fanuc_hardware_module_without_geometry_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "fanuc_hardware_module_without_geometry",
    default_config = "fanuc_module_without_geometry_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":fanuc_hardware_module_without_geometry_manifest",
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/hardware_modules/sim_bus:sim_bus_hardware_module_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

hardware_module_manifest(
    name = "lr_mate_200id_7l_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "lr_mate_200id_7l_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "lr_mate_200id_7l_hardware_module_type_service_node",
    default_config = ":lr_mate_200id_7l_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":lr_mate_200id_7l_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "lr_mate_200id_7l_hardware_module_type_scene_object_node",
    manifest = "lr_mate_200id_7l_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:lr_mate_200id_7l_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "lr_mate_200id_7l_hardware_module_type",
    assets = [
        ":lr_mate_200id_7l_hardware_module_type_scene_object_node",
        ":lr_mate_200id_7l_hardware_module_type_service_node",
    ],
    manifest = "lr_mate_200id_7l_manifest.textproto",
)

hardware_module_manifest(
    name = "lr_mate_200id_4s_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "lr_mate_200id_4s_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "lr_mate_200id_4s_hardware_module_type_service_node",
    default_config = ":lr_mate_200id_4s_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":lr_mate_200id_4s_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "lr_mate_200id_4s_hardware_module_type_scene_object_node",
    manifest = "lr_mate_200id_4s_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:lr_mate_200id_4s_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "lr_mate_200id_4s_hardware_module_type",
    assets = [
        ":lr_mate_200id_4s_hardware_module_type_scene_object_node",
        ":lr_mate_200id_4s_hardware_module_type_service_node",
    ],
    manifest = "lr_mate_200id_4s_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_10ia_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_10ia_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_10ia_hardware_module_type_service_node",
    default_config = ":crx_10ia_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_10ia_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "crx_10ia_hardware_module_type_scene_object_node",
    manifest = "crx_10ia_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:crx_10ia_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "crx_10ia_hardware_module_type",
    assets = [
        ":crx_10ia_hardware_module_type_scene_object_node",
        ":crx_10ia_hardware_module_type_service_node",
    ],
    manifest = "crx_10ia_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_10ia_l_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_10ia_l_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_10ia_l_hardware_module_type_service_node",
    default_config = ":crx_10ia_l_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_10ia_l_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "crx_10ia_l_hardware_module_type_scene_object_node",
    manifest = "crx_10ia_l_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:crx_10ia_l_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "crx_10ia_l_hardware_module_type",
    assets = [
        ":crx_10ia_l_hardware_module_type_scene_object_node",
        ":crx_10ia_l_hardware_module_type_service_node",
    ],
    manifest = "crx_10ia_l_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_20ia_l_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_20ia_l_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_20ia_l_hardware_module_type_service_node",
    default_config = ":crx_20ia_l_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_20ia_l_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "crx_20ia_l_hardware_module_type_scene_object_node",
    manifest = "crx_20ia_l_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:crx_20ia_l_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "crx_20ia_l_hardware_module_type",
    assets = [
        ":crx_20ia_l_hardware_module_type_scene_object_node",
        ":crx_20ia_l_hardware_module_type_service_node",
    ],
    manifest = "crx_20ia_l_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_30ia_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_30ia_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_30ia_hardware_module_type_service_node",
    default_config = ":crx_30ia_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_30ia_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "crx_30ia_hardware_module_type_scene_object_node",
    manifest = "crx_30ia_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:crx_30ia_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "crx_30ia_hardware_module_type",
    assets = [
        ":crx_30ia_hardware_module_type_scene_object_node",
        ":crx_30ia_hardware_module_type_service_node",
    ],
    manifest = "crx_30ia_manifest.textproto",
)

intrinsic_service(
    name = "lr_10ia_10_hardware_module_type_service_node",
    default_config = ":lr_10ia_10_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":lr_10ia_10_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "lr_10ia_10_hardware_module_type_scene_object_node",
    manifest = "lr_10ia_10_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:lr_10ia_10_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "lr_10ia_10_hardware_module_type",
    assets = [
        ":lr_10ia_10_hardware_module_type_scene_object_node",
        ":lr_10ia_10_hardware_module_type_service_node",
    ],
    manifest = "lr_10ia_10_manifest.textproto",
)

hardware_module_manifest(
    name = "m_20id_35_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "m_20id_35_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "m_20id_35_hardware_module_type_service_node",
    default_config = ":m_20id_35_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":m_20id_35_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "m_20id_35_hardware_module_type_scene_object_node",
    manifest = "m_20id_35_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:m_20id_35_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "m_20id_35_hardware_module_type",
    assets = [
        ":m_20id_35_hardware_module_type_scene_object_node",
        ":m_20id_35_hardware_module_type_service_node",
    ],
    manifest = "m_20id_35_manifest.textproto",
)

hardware_module_manifest(
    name = "m_20id_25_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "m_20id_25_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "m_20id_25_hardware_module_type_service_node",
    default_config = ":m_20id_25_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":m_20id_25_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "m_20id_25_hardware_module_type_scene_object_node",
    manifest = "m_20id_25_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:m_20id_25_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "m_20id_25_hardware_module_type",
    assets = [
        ":m_20id_25_hardware_module_type_scene_object_node",
        ":m_20id_25_hardware_module_type_service_node",
    ],
    manifest = "m_20id_25_manifest.textproto",
)

hardware_module_manifest(
    name = "m_710id_50m_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "m_710id_50m_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "m_710id_50m_hardware_module_type_service_node",
    default_config = ":m_710id_50m_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":m_710id_50m_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "m_710id_50m_hardware_module_type_scene_object_node",
    manifest = "m_710id_50m_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:m_710id_50m_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "m_710id_50m_hardware_module_type",
    assets = [
        ":m_710id_50m_hardware_module_type_scene_object_node",
        ":m_710id_50m_hardware_module_type_service_node",
    ],
    manifest = "m_710id_50m_manifest.textproto",
)

hardware_module_manifest(
    name = "lr_mate_200id_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "lr_mate_200id_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "lr_mate_200id_hardware_module_type_service_node",
    default_config = ":lr_mate_200id_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":lr_mate_200id_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "lr_mate_200id_hardware_module_type_scene_object_node",
    manifest = "lr_mate_200id_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:lr_mate_200id_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "lr_mate_200id_hardware_module_type",
    assets = [
        ":lr_mate_200id_hardware_module_type_scene_object_node",
        ":lr_mate_200id_hardware_module_type_service_node",
    ],
    manifest = "lr_mate_200id_manifest.textproto",
)

hardware_module_manifest(
    name = "m_10id_12_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "m_10id_12_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "m_10id_12_hardware_module_type_service_node",
    default_config = ":m_10id_12_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":m_10id_12_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "m_10id_12_hardware_module_type_scene_object_node",
    manifest = "m_10id_12_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:m_10id_12_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "m_10id_12_hardware_module_type",
    assets = [
        ":m_10id_12_hardware_module_type_scene_object_node",
        ":m_10id_12_hardware_module_type_service_node",
    ],
    manifest = "m_10id_12_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_20ia_l_r50ia_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_20ia_l_r50ia_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_20ia_l_r50ia_hardware_module_type_service_node",
    default_config = ":crx_20ia_l_r50ia_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_20ia_l_r50ia_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_hardware_device(
    name = "crx_20ia_l_r50ia_hardware_module_type",
    assets = [
        ":crx_20ia_l_hardware_module_type_scene_object_node",
        ":crx_20ia_l_r50ia_hardware_module_type_service_node",
    ],
    manifest = "crx_20ia_l_r50ia_manifest.textproto",
)

hardware_module_manifest(
    name = "crx_30ia_r50ia_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "crx_30ia_r50ia_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "crx_30ia_r50ia_hardware_module_type_service_node",
    default_config = ":crx_30ia_r50ia_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":crx_30ia_r50ia_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_hardware_device(
    name = "crx_30ia_r50ia_hardware_module_type",
    assets = [
        ":crx_30ia_hardware_module_type_scene_object_node",
        ":crx_30ia_r50ia_hardware_module_type_service_node",
    ],
    manifest = "crx_30ia_r50ia_manifest.textproto",
)

hardware_module_manifest(
    name = "lr_10ia_10_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "lr_10ia_10_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

hardware_module_manifest(
    name = "lr_10ia_10_r50ia_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "lr_10ia_10_r50ia_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "lr_10ia_10_r50ia_hardware_module_type_service_node",
    default_config = ":lr_10ia_10_r50ia_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":lr_10ia_10_r50ia_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_hardware_device(
    name = "lr_10ia_10_r50ia_hardware_module_type",
    assets = [
        ":lr_10ia_10_hardware_module_type_scene_object_node",
        ":lr_10ia_10_r50ia_hardware_module_type_service_node",
    ],
    manifest = "lr_10ia_10_r50ia_manifest.textproto",
)

hardware_module_manifest(
    name = "r_2000ic_210l_hardware_module_manifest",
    image = ":fanuc_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "r_2000ic_210l_hardware_module_type_service_node_manifest.textproto",
    provides_service_inspection = True,
    service_proto_prefixes = [
        "/intrinsic_proto.icon.LimitProviderService/",
        "/intrinsic_proto.icon.RobotControlBoxSetupService/",
    ],
)

intrinsic_service(
    name = "r_2000ic_210l_hardware_module_type_service_node",
    default_config = ":r_2000ic_210l_module_config.textproto",
    images = [
        ":fanuc_hardware_module_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":r_2000ic_210l_hardware_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        ":fanuc_config_proto",
        ":fanuc_inspection_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_inspection_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_proto",
    ],
)

intrinsic_scene_object(
    name = "r_2000ic_210l_hardware_module_type_scene_object_node",
    manifest = "r_2000ic_210l_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:r_2000ic_210l_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "r_2000ic_210l_hardware_module_type",
    assets = [
        ":r_2000ic_210l_hardware_module_type_scene_object_node",
        ":r_2000ic_210l_hardware_module_type_service_node",
    ],
    manifest = "r_2000ic_210l_manifest.textproto",
)

hardware_module_manifest(
    name = "loopback_hal_module_manifest",
    image = "//intrinsic_control/intrinsic/icon/hardware_modules/loopback:loopback_hardware_module_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/loopback:loopback_hardware_module_image.tar",
    manifest = "r_2000_loopback_hardware_module_type_service_node_manifest.textproto",
)

intrinsic_service(
    name = "r_2000_loopback_hardware_module_type_service_node",
    default_config = ":loopback_hwm_config.textproto",
    images = ["//intrinsic_control/intrinsic/icon/hardware_modules/loopback:loopback_hardware_module_image.tar"],
    manifest = ":loopback_hal_module_manifest",
    visibility = ["//visibility:private"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hardware_modules/loopback:loopback_config_proto",
    ],
)

intrinsic_scene_object(
    name = "r_2000_loopback_hardware_module_type_scene_object_node",
    manifest = "r_2000_loopback_hardware_module_type_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/fanuc:r_2000ic_210l_scene_object",
    visibility = ["//visibility:private"],
)

intrinsic_hardware_device(
    name = "r_2000_loopback_hardware_module_type",
    assets = [
        ":r_2000_loopback_hardware_module_type_scene_object_node",
        ":r_2000_loopback_hardware_module_type_service_node",
    ],
    manifest = "loopback_manifest.textproto",
)

cc_library(
    name = "fanuc_verification_and_setup_service",
    srcs = ["fanuc_verification_and_setup_service.cc"],
    hdrs = ["fanuc_verification_and_setup_service.h"],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_verification_and_setup_manager",
        "//intrinsic_control/intrinsic/icon/hardware_modules:log_report",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_cc_grpc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_state_machine",
        "//intrinsic_sdk/intrinsic/util:proto_time",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/status:status_conversion_grpc",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/algorithm:container",
        "@abseil-cpp//absl/cleanup",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_protobuf//:protobuf",
    ],
)

cc_test(
    name = "fanuc_verification_and_setup_service_test",
    srcs = ["fanuc_verification_and_setup_service_test.cc"],
    deps = [
        ":fanuc_config_cc_proto",
        ":fanuc_verification_and_setup_manager",
        ":fanuc_verification_and_setup_service",
        "//intrinsic_control/intrinsic/icon/hardware_modules:log_report",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_cc_grpc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_service_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules:robot_control_box_setup_state_machine",
        "//intrinsic_sdk/intrinsic/util/status:status_conversion_grpc",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "limit_provider_service",
    srcs = ["limit_provider_service.cc"],
    hdrs = ["limit_provider_service.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:limit_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:stream_motion_interface",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits_xd",
        "//intrinsic_sdk/intrinsic/util/status:status_conversion_grpc",
        "@com_github_grpc_grpc//:grpc++",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_test(
    name = "limit_provider_service_test",
    srcs = ["limit_provider_service_test.cc"],
    deps = [
        ":limit_provider_service",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:limit_utils",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/util/status:status_conversion_grpc",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_grpc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:limit_provider_service_cc_proto",
    ],
)

filegroup(
    name = "fanuc_robots_core",
    srcs = [
        "README.md",
        ":crx_10ia_hardware_module_type",
        ":crx_10ia_l_hardware_module_type",
        ":crx_20ia_l_hardware_module_type",
        ":crx_20ia_l_r50ia_hardware_module_type",
        ":crx_30ia_hardware_module_type",
        ":crx_30ia_r50ia_hardware_module_type",
        ":lr_10ia_10_hardware_module_type",
        ":lr_10ia_10_r50ia_hardware_module_type",
        ":lr_mate_200id_4s_hardware_module_type",
        ":lr_mate_200id_7l_hardware_module_type",
        ":lr_mate_200id_hardware_module_type",
        ":m_10id_12_hardware_module_type",
        ":m_20id_25_hardware_module_type",
        ":m_20id_35_hardware_module_type",
        ":m_710id_50m_hardware_module_type",
        ":r_2000_loopback_hardware_module_type",
        ":r_2000ic_210l_hardware_module_type",
    ],
)
