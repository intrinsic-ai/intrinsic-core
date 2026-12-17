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

load("@com_github_grpc_grpc//bazel:cc_grpc_library.bzl", "cc_grpc_library")
load("@com_google_protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("//bazel:cc_macros.bzl", "cc_library")
load("//bazel:protos.bzl", "proto_library")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

package(default_visibility = [
    "//visibility:public",
])

cc_library(
    name = "joint_position_log_buffer",
    srcs = ["joint_position_log_buffer.cc"],
    hdrs = ["joint_position_log_buffer.h"],
    deps = [
        "//intrinsic/logging:log_item_builder",
        "//intrinsic_control/intrinsic/icon/common:topic_names",
        "//intrinsic_control/intrinsic/icon/interprocess:lockable_binary_futex",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_state",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/logging:data_logger_client",
        "//intrinsic_sdk/intrinsic/logging/proto:log_item_cc_proto",
        "//intrinsic_sdk/intrinsic/platform/common/buffers:rt_queue",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@intrinsic_apis//intrinsic/logging/proto:context_cc_proto",
    ],
)

proto_library(
    name = "robot_control_box_setup_service_proto",
    srcs = ["robot_control_box_setup_service.proto"],
    deps = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_proto",
        "@com_google_protobuf//:duration_proto",
        "@com_google_protobuf//:empty_proto",
        "@com_google_protobuf//:timestamp_proto",
    ],
)

cc_proto_library(
    name = "robot_control_box_setup_service_cc_proto",
    deps = [":robot_control_box_setup_service_proto"],
)

cc_grpc_library(
    name = "robot_control_box_setup_service_cc_grpc_proto",
    srcs = [":robot_control_box_setup_service_proto"],
    grpc_only = True,
    deps = [":robot_control_box_setup_service_cc_proto"],
)

go_proto_library(
    name = "robot_control_box_setup_service_go_proto",
    compilers = [
        "@io_bazel_rules_go//proto:go_grpc_v2",
        "@io_bazel_rules_go//proto:go_proto",
    ],
    importpath = "intrinsic/icon/hardware_modules/robot_control_box_setup_service_go_proto",
    protos = [":robot_control_box_setup_service_proto"],
    visibility = ["//intrinsic:intrinsic_internal"],
    deps = ["//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_go_proto"],
)

cc_library(
    name = "log_report",
    srcs = ["log_report.cc"],
    hdrs = ["log_report.h"],
    deps = [
        ":robot_control_box_setup_service_cc_proto",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "robot_control_box_setup_state_machine",
    srcs = ["robot_control_box_setup_state_machine.cc"],
    hdrs = ["robot_control_box_setup_state_machine.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "@abseil-cpp//absl/log",
    ],
)
