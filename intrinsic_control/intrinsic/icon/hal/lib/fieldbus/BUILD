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

package(
    default_visibility = [
        "//visibility:public",
    ],
)

cc_library(
    name = "process_variable",
    srcs = ["process_variable.cc"],
    hdrs = ["process_variable.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
    ],
)

cc_library(
    name = "process_variable_utils",
    srcs = ["process_variable_utils.cc"],
    hdrs = ["process_variable_utils.h"],
    deps = [
        ":process_variable",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
    ],
)

cc_test(
    name = "process_variable_utils_test",
    srcs = ["process_variable_utils_test.cc"],
    deps = [
        ":fake_variable_registry",
        ":process_variable_utils",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "@abseil-cpp//absl/status",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "value_pattern_utils",
    srcs = ["value_pattern_utils.cc"],
    hdrs = ["value_pattern_utils.h"],
    deps = [
        ":process_variable",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
    ],
)

cc_test(
    name = "value_pattern_utils_test",
    srcs = ["value_pattern_utils_test.cc"],
    deps = [
        ":process_variable",
        ":value_pattern_utils",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "service_variable",
    srcs = ["service_variable.cc"],
    hdrs = ["service_variable.h"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_test(
    name = "service_variable_test",
    srcs = ["service_variable_test.cc"],
    deps = [
        ":service_variable",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_test(
    name = "process_variable_test",
    srcs = ["process_variable_test.cc"],
    deps = [
        ":process_variable",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_sdk/intrinsic/util:demangle",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "variable_registry",
    hdrs = ["variable_registry.h"],
    deps = [
        ":process_variable",
        ":service_variable",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_library(
    name = "async_device_request",
    srcs = ["async_device_request.cc"],
    hdrs = ["async_device_request.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/utils:async_request",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
    ],
)

cc_test(
    name = "async_device_request_test",
    srcs = ["async_device_request_test.cc"],
    deps = [
        ":async_device_request",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "//intrinsic_sdk/intrinsic/platform/common/buffers:rt_promise",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/time",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "bus_component",
    hdrs = ["bus_component.h"],
    deps = [
        ":async_device_request",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_or",
    ],
)

cc_library(
    name = "bus_component_factory",
    hdrs = ["bus_component_factory.h"],
    deps = [
        ":bus_component",
        ":device_init_context",
        ":variable_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_init_context",
        "@abseil-cpp//absl/log",
        "@com_github_grpc_grpc//:grpc++",
    ],
)

cc_library(
    name = "fake_variable_registry",
    srcs = ["fake_variable_registry.cc"],
    hdrs = ["fake_variable_registry.h"],
    deps = [
        ":process_variable",
        ":service_variable",
        ":variable_registry",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
    ],
)

cc_test(
    name = "fake_variable_registry_test",
    srcs = ["fake_variable_registry_test.cc"],
    deps = [
        ":fake_variable_registry",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status_matchers",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "device_init_context",
    hdrs = ["device_init_context.h"],
    deps = [
        ":variable_registry",
        "//intrinsic_control/intrinsic/icon/hal:hardware_interface_registry",
        "@com_github_grpc_grpc//:grpc++",
    ],
)
