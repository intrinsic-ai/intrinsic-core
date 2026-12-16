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
load("//bazel:cc_macros.bzl", "cc_library")
load("//bazel:protos.bzl", "proto_library")
load("//intrinsic_control/intrinsic/icon/hal/bzl:hardware_module_binary.bzl", "hardware_module_binary")
load("//intrinsic_control/intrinsic/icon/hal/bzl:hardware_module_image.bzl", "hardware_module_image")
load("//intrinsic_control/intrinsic/icon/hal/bzl:resources.bzl", "hardware_module_manifest", "wrap_in_any_textproto")
load("//intrinsic_control/intrinsic/icon/testing:cc_test_and_malloc_test.bzl", "cc_test_and_malloc_test")
load("//intrinsic_sdk/intrinsic/assets/hardware_devices/build_defs:hardware_device.bzl", "intrinsic_hardware_device")
load("//intrinsic_sdk/intrinsic/assets/scene_objects/build_defs:scene_object.bzl", "intrinsic_scene_object")
load("//intrinsic_sdk/intrinsic/assets/services/build_defs:services.bzl", "intrinsic_service")
load("//intrinsic_sdk/intrinsic/util/proto/build_defs/testing:text_proto_test.bzl", "text_proto_test_suite")

package(default_visibility = ["//visibility:public"])

exports_files([
    "fci_hwm_default_config.pbtxt",
])

proto_library(
    name = "fci_proto",
    srcs = ["fci.proto"],
)

cc_proto_library(
    name = "fci_cc_proto",
    deps = [":fci_proto"],
)

alias(
    name = "libfranka",
    actual = "@libfranka//:franka",
    visibility = ["//visibility:private"],
)

cc_library(
    name = "fci_robot_interface",
    hdrs = ["fci_robot_interface.h"],
    visibility = ["//visibility:private"],
    deps = [
        ":libfranka",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
    ],
)

cc_library(
    name = "fci_robot_wrapper",
    srcs = ["fci_robot_wrapper.cc"],
    hdrs = ["fci_robot_wrapper.h"],
    copts = [
        "-fexceptions",  # libfranka throws exceptions
    ],
    features = [
        "-use_header_modules",  # Incompatible with -fexceptions.
    ],
    visibility = ["//visibility:private"],
    deps = [
        ":fci_robot_interface",
        ":libfranka",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "//intrinsic_sdk/intrinsic/util/thread:thread_utils",
        "@abseil-cpp//absl/functional:bind_front",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_library(
    name = "fci",
    srcs = ["fci.cc"],
    hdrs = ["fci.h"],
    visibility = ["//visibility:private"],
    deps = [
        ":fci_cc_proto",
        ":fci_robot_interface",
        ":fci_robot_wrapper",
        ":libfranka",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_handle",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_traits",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_init_context",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_interface",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_registry",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_utils",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_utils",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:core_time",
        "//intrinsic_control/intrinsic/icon/utils:fixed_str_cat",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "//intrinsic_control/intrinsic/icon/utils:realtime_guard",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:time",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/functional:bind_front",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/time",
        "@com_google_protobuf//:protobuf_lite",
    ],
    alwayslink = 1,
)

cc_test_and_malloc_test(
    name = "fci_test",
    srcs = ["fci_test.cc"],
    deps = [
        ":fci",
        ":fci_cc_proto",
        ":fci_robot_interface",
        ":libfranka",
        "//intrinsic_control/intrinsic/icon/hal:default_hardware_interfaces",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_proxy",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_runtime",
        "//intrinsic_control/intrinsic/icon/hal:module_config",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:hardware_module_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_command_fbs_cc",
        "//intrinsic_control/intrinsic/icon/hal/interfaces:joint_state_fbs_cc",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_control/intrinsic/icon/testing:malloc_test",
        "//intrinsic_control/intrinsic/icon/utils:core_time",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:time",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@com_github_grpc_grpc//:grpc++",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest",
    ],
)

text_proto_test_suite(
    name = "fci_proto_tests",
    srcs = [
        "fci_hwm_default_config.pbtxt",
    ],
    message = "intrinsic_proto.icon.HardwareModuleConfig",
    deps = [
        ":fci_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
    ],
)

hardware_module_binary(
    name = "fci_hwm_main",
    hardware_module_lib = ":fci",
)

hardware_module_image(
    name = "fci_hwm_image",
    hardware_module_binary = "fci_hwm_main",
)

wrap_in_any_textproto(
    name = "fci_hwm_config",
    src = ":fci_hwm_default_config.pbtxt",
)

hardware_module_manifest(
    name = "franka_hardware_module_without_geometry_manifest",
    image = ":fci_hwm_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "manifest.textproto",
)

intrinsic_service(
    name = "franka_hardware_module_without_geometry",
    # Typically, the config may need to be adjusted in a local copy for the
    # intrinsic_resource_instance to set the IPs and other parameters for a specific robot.
    default_config = ":fci_hwm_config",
    images = [
        ":fci_hwm_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":franka_hardware_module_without_geometry_manifest",
    deps = [
        ":fci_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hardware_modules/sim_bus:sim_bus_hardware_module_proto",
    ],
)

intrinsic_scene_object(
    name = "franka_fr3_hardware_module_scene_object_node",
    manifest = "franka_fr3_hardware_module_scene_object_node_manifest.textproto",
    scene_object = "//intrinsic_control/intrinsic/models/robot_definitions/franka_fr3:fr3_scene_object",
    visibility = ["//visibility:private"],
)

hardware_module_manifest(
    name = "franka_fr3_hardware_module_service_manifest_compiled",
    image = ":fci_hwm_image.tar",
    image_sim = "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    manifest = "franka_fr3_hardware_module_service_node_manifest.textproto",
)

intrinsic_service(
    name = "franka_fr3_hardware_module_service_node",
    default_config = ":fci_hwm_config",
    images = [
        ":fci_hwm_image.tar",
        "//intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub:gazebo_hwm_stub_image.tar",
    ],
    manifest = ":franka_fr3_hardware_module_service_manifest_compiled",
    visibility = ["//visibility:private"],
    deps = [
        ":fci_proto",
        "@intrinsic_apis//intrinsic/assets/services/proto/v1:service_state_proto",
        "@intrinsic_apis//intrinsic/icon/hal/proto:hardware_module_config_proto",
        "@intrinsic_apis//intrinsic/icon/hardware_modules/sim_bus:sim_bus_hardware_module_proto",
    ],
)

intrinsic_hardware_device(
    name = "franka_fr3_hardware_module",
    assets = [
        ":franka_fr3_hardware_module_scene_object_node",
        ":franka_fr3_hardware_module_service_node",
    ],
    manifest = "franka_fr3_hardware_module_manifest.textproto",
)

filegroup(
    name = "franka_robots_core",
    srcs = [
        "README.md",
        ":franka_fr3_hardware_module",
        ":franka_hardware_module_without_geometry",
    ],
)
