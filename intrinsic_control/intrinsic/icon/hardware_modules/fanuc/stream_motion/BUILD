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

load("//bazel:cc_macros.bzl", "cc_library", "cc_test")
load("//intrinsic_control/intrinsic/icon/testing:cc_test_and_malloc_test.bzl", "cc_test_and_malloc_test")

package(default_visibility = ["//visibility:public"])

exports_files([
    "fanuc_stream_motion_dissector.lua",
])

cc_library(
    name = "packet_types",
    hdrs = [
        "packet_types.h",
    ],
)

cc_library(
    name = "packets",
    hdrs = [
        "packets.h",
    ],
    deps = [
        ":packet_types",
        "//intrinsic_control/intrinsic/icon/utils:byte_order",
        "@abseil-cpp//absl/base:core_headers",
    ],
)

cc_test(
    name = "packets_test",
    srcs = ["packets_test.cc"],
    deps = [
        ":packets",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "packet_utils",
    srcs = ["packet_utils.cc"],
    hdrs = [
        "packet_utils.h",
    ],
    deps = [
        ":packet_types",
        ":packets",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_sdk/intrinsic/math:units",
        "@abseil-cpp//absl/types:span",
    ],
)

cc_test(
    name = "packet_utils_test",
    srcs = ["packet_utils_test.cc"],
    deps = [
        ":packet_utils",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_sdk/intrinsic/math:units",
        "@abseil-cpp//absl/status:status",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "limit_utils",
    srcs = ["limit_utils.cc"],
    hdrs = ["limit_utils.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_test_and_malloc_test(
    name = "limit_utils_test",
    srcs = ["limit_utils_test.cc"],
    deps = [
        ":limit_utils",
        ":packets",
        "//intrinsic_control/intrinsic/icon/testing:malloc_test",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "@abseil-cpp//absl/functional:any_invocable",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings:string_view",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_library(
    name = "stream_motion_interface",
    srcs = ["stream_motion_interface.cc"],
    hdrs = [
        "stream_motion_interface.h",
    ],
    deps = [
        ":packet_utils",
        ":packets",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:adio_manager_interface",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/interprocess:binary_futex",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_control/intrinsic/icon/utils:udp_server_client",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/math:units",
        "@abseil-cpp//absl/status:status",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "strict_protocol_adio_manager",
    srcs = [
        "strict_protocol_adio_manager.cc",
    ],
    hdrs = [
        "strict_protocol_adio_manager.h",
    ],
    deps = [
        ":packets",
        ":stream_motion_interface",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_traits",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:adio_manager_base",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:opcua_client",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "//intrinsic_control/intrinsic/icon/utils:realtime_stack_trace",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "//intrinsic_sdk/intrinsic/logging/proto:log_item_cc_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@intrinsic_apis//intrinsic/icon/control/parts/hal/adio_part:hal_adio_part_config_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/logging/proto:context_cc_proto",
    ],
)

cc_library(
    name = "strict_protocol_stream_motion_client",
    srcs = ["strict_protocol_stream_motion_client.cc"],
    hdrs = [
        "strict_protocol_stream_motion_client.h",
    ],
    deps = [
        ":stream_motion_interface",
        ":strict_protocol_adio_manager",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:adio_manager_interface",
    ],
)

cc_test(
    name = "strict_protocol_stream_motion_client_test",
    srcs = ["strict_protocol_stream_motion_client_test.cc"],
    deps = [
        ":packet_types",
        ":packets",
        ":strict_protocol_stream_motion_client",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:mock_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_sdk/intrinsic/math:units",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "//intrinsic_sdk/intrinsic/util/thread",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "auto_clamping_protocol_adio_manager",
    srcs = [
        "auto_clamping_protocol_adio_manager.cc",
    ],
    hdrs = [
        "auto_clamping_protocol_adio_manager.h",
    ],
    deps = [
        ":packets",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:adio_manager_base",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:opcua_client",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/time",
    ],
)

cc_test(
    name = "auto_clamping_protocol_adio_manager_test",
    srcs = ["auto_clamping_protocol_adio_manager_test.cc"],
    deps = [
        ":auto_clamping_protocol_adio_manager",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:adio_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_opcua_server",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_client",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "auto_clamping_protocol_stream_motion_client",
    srcs = ["auto_clamping_protocol_stream_motion_client.cc"],
    hdrs = [
        "auto_clamping_protocol_stream_motion_client.h",
    ],
    deps = [
        ":auto_clamping_protocol_adio_manager",
        ":stream_motion_interface",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:adio_manager_interface",
        "//intrinsic_sdk/intrinsic/math:units",
    ],
)

cc_test(
    name = "auto_clamping_protocol_stream_motion_client_test",
    srcs = ["auto_clamping_protocol_stream_motion_client_test.cc"],
    deps = [
        ":auto_clamping_protocol_stream_motion_client",
        ":packet_types",
        ":packets",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:mock_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_sdk/intrinsic/math:units",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "//intrinsic_sdk/intrinsic/util/thread",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "stream_motion_client_factory",
    srcs = ["stream_motion_client_factory.cc"],
    hdrs = ["stream_motion_client_factory.h"],
    deps = [
        ":auto_clamping_protocol_stream_motion_client",
        ":stream_motion_interface",
        ":strict_protocol_stream_motion_client",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status:status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
    ],
)

cc_test_and_malloc_test(
    name = "strict_protocol_adio_manager_test",
    srcs = ["strict_protocol_adio_manager_test.cc"],
    deps = [
        ":strict_protocol_adio_manager",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_traits",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:adio_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:icon_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:io_controller_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:opcua_client",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/testing:fanuc_opcua_server",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_client",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_raii_types",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest",
        "@open62541",
    ],
)
