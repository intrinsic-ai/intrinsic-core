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

package(default_visibility = ["//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:__subpackages__"])

cc_library(
    name = "fanuc_opcua_server",
    testonly = True,
    srcs = ["fanuc_opcua_server.cc"],
    hdrs = ["fanuc_opcua_server.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:opcua_client",
        "//intrinsic_hardware/intrinsic/hardware/opcua:opcua_server",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status:statusor",
        "@open62541",
    ],
)

cc_library(
    name = "fanuc_fake_ftp_server",
    testonly = True,
    srcs = ["fanuc_fake_ftp_server.cc"],
    hdrs = ["fanuc_fake_ftp_server.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:tcp_server_client",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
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

cc_library(
    name = "fanuc_fake_stream_motion_server",
    testonly = True,
    srcs = ["fanuc_fake_stream_motion_server.cc"],
    hdrs = ["fanuc_fake_stream_motion_server.h"],
    deps = [
        ":stream_motion_server_adapter",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:stream_motion_interface",
        "//intrinsic_kinematics/intrinsic/kinematics/types:joint_limits",
        "//intrinsic_sdk/intrinsic/util:invalid_until_set",
        "//intrinsic_sdk/intrinsic/util/status:ret_check",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/synchronization",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "strict_protocol_fake_stream_motion_server",
    testonly = True,
    srcs = ["strict_protocol_fake_stream_motion_server.cc"],
    hdrs = ["strict_protocol_fake_stream_motion_server.h"],
    deps = [
        ":fanuc_fake_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_types",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "//intrinsic_sdk/intrinsic/math:units",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/synchronization",
    ],
)

cc_library(
    name = "auto_clamping_protocol_fake_stream_motion_server",
    testonly = True,
    srcs = ["auto_clamping_protocol_fake_stream_motion_server.cc"],
    hdrs = ["auto_clamping_protocol_fake_stream_motion_server.h"],
    deps = [
        ":fanuc_fake_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_types",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "//intrinsic_sdk/intrinsic/math:units",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/synchronization",
    ],
)

cc_library(
    name = "fake_stream_motion_server_factory",
    testonly = True,
    srcs = ["fake_stream_motion_server_factory.cc"],
    hdrs = ["fake_stream_motion_server_factory.h"],
    deps = [
        ":auto_clamping_protocol_fake_stream_motion_server",
        ":fanuc_fake_stream_motion_server",
        ":strict_protocol_fake_stream_motion_server",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_library(
    name = "mock_stream_motion_server",
    testonly = True,
    hdrs = ["mock_stream_motion_server.h"],
    deps = [
        ":stream_motion_server_adapter",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "@abseil-cpp//absl/status",
    ],
)

cc_library(
    name = "stream_motion_server_adapter",
    testonly = True,
    srcs = ["stream_motion_server_adapter.cc"],
    hdrs = ["stream_motion_server_adapter.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_types",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_macro",
        "//intrinsic_control/intrinsic/icon/utils:udp_server_client",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/functional:bind_front",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
    ],
)

cc_test(
    name = "fanuc_fake_stream_motion_server_test",
    srcs = ["fanuc_fake_stream_motion_server_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":fake_stream_motion_server_factory",
        ":fanuc_fake_stream_motion_server",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:fanuc_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packet_utils",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:packets",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:stream_motion_client_factory",
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc/stream_motion:stream_motion_interface",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
        "@abseil-cpp//absl/functional:function_ref",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)
