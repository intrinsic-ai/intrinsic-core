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
        "//intrinsic/skills/apps/icon2:__subpackages__",
        "//intrinsic_control/intrinsic/icon:__subpackages__",
    ],
)

cc_library(
    name = "action_builder",
    srcs = ["action_builder.cc"],
    hdrs = ["action_builder.h"],
    deps = [
        ":force_primitive_utils",
        "//intrinsic/manipulation/skills/force:contact_stiffness_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_action_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_info",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_reference_generators_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_info",
        "//intrinsic_control/intrinsic/icon/control/algorithms:compute_critical_damping",
        "//intrinsic_control/intrinsic/icon/control/algorithms:directional_stiffness",
        "//intrinsic_control/intrinsic/icon/control/algorithms:overdamping",
        "//intrinsic_control/intrinsic/icon/control/algorithms:selection_matrix_helpers",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:controller_params_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_control/intrinsic/icon/proto:eigen_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/math:twist",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@com_gitlab_libeigen_eigen//:eigen",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_cc_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
        "@intrinsic_apis//intrinsic/math/proto:pose_cc_proto",
    ],
)

cc_test(
    name = "action_builder_test",
    srcs = ["action_builder_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":action_builder",
        "//intrinsic/manipulation/skills/force:contact_stiffness_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_info",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_reference_generators_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_info",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:controller_params_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_control/intrinsic/icon/proto:eigen_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_github_inazarenko_protobuf_matchers//protobuf-matchers",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_cc_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_library(
    name = "state_machine_builder",
    srcs = ["state_machine_builder.cc"],
    hdrs = ["state_machine_builder.h"],
    visibility = ["//intrinsic/skills/apps/icon2:__subpackages__"],
    deps = [
        ":condition_builder",
        ":force_primitive_utils",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_info",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:stop_info",
        "//intrinsic_control/intrinsic/icon/actions:tare_force_torque_sensor_info",
        "//intrinsic_control/intrinsic/icon/cc_client:client_utils",
        "//intrinsic_control/intrinsic/icon/cc_client:condition",
        "//intrinsic_control/intrinsic/icon/cc_client:session",
        "//intrinsic_control/intrinsic/icon/common:builtins",
        "//intrinsic_control/intrinsic/icon/common:id_types",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:conditions_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:statemachine_cc_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread:concurrent_queue",
        "@abseil-cpp//absl/base:core_headers",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@gloop//gloop/util/gtl:iterator_adaptors",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
    ],
)

cc_test(
    name = "state_machine_builder_test",
    srcs = ["state_machine_builder_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":state_machine_builder",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_info",
        "//intrinsic_control/intrinsic/icon/actions:tare_force_torque_sensor_info",
        "//intrinsic_control/intrinsic/icon/cc_client:session",
        "//intrinsic_control/intrinsic/icon/common:builtins",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:statemachine_cc_proto",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
    ],
)

cc_library(
    name = "trajectory_action_builder",
    srcs = ["trajectory_action_builder.cc"],
    hdrs = ["trajectory_action_builder.h"],
    deps = [
        ":force_primitive_utils",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_action_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_trajectory_primitive_info",
        "//intrinsic_control/intrinsic/icon/actions:impedance_trajectory_generators_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_admittance_info",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_cc_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_test(
    name = "trajectory_action_builder_test",
    srcs = ["trajectory_action_builder_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":trajectory_action_builder",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_trajectory_primitive_info",
        "//intrinsic_control/intrinsic/icon/actions:impedance_trajectory_generators_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_admittance_info",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/math:pose3",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_github_inazarenko_protobuf_matchers//protobuf-matchers",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_cc_proto",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_cc_proto",
    ],
)

cc_library(
    name = "force_primitive_utils",
    srcs = ["force_primitive_utils.cc"],
    hdrs = ["force_primitive_utils.h"],
    deps = [
        "//intrinsic/manipulation/skills/force:contact_stiffness_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_info",
        "//intrinsic_control/intrinsic/icon/actions:force_trajectory_primitive_info",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:almost_equals",
        "//intrinsic_sdk/intrinsic/math:proto_conversion",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
    ],
)

cc_test(
    name = "force_primitive_utils_test",
    srcs = ["force_primitive_utils_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":force_primitive_utils",
        "//intrinsic/manipulation/skills/force:contact_stiffness_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_info",
        "//intrinsic_control/intrinsic/icon/actions:force_trajectory_primitive_info",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@com_github_inazarenko_protobuf_matchers//protobuf-matchers",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
    ],
)

cc_library(
    name = "condition_builder",
    srcs = ["condition_builder.cc"],
    hdrs = ["condition_builder.h"],
    visibility = ["//visibility:private"],
    deps = [
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_info",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/cc_client:condition",
        "//intrinsic_control/intrinsic/icon/common:builtins",
        "//intrinsic_control/intrinsic/icon/control:state_variable_path_parsing",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:conditions_cc_proto",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_control/intrinsic/icon/proto:cart_space_conversion",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/math:twist",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@gloop//gloop/util/gtl:flat_set",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:types_cc_proto",
    ],
)

cc_test(
    name = "condition_builder_test",
    srcs = ["condition_builder_test.cc"],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":condition_builder",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_info",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_cc_proto",
        "//intrinsic_control/intrinsic/icon/cc_client:client_utils",
        "//intrinsic_control/intrinsic/icon/cc_client:condition",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_cc_proto",
        "//intrinsic_sdk/intrinsic/util/proto:parse_text_proto",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:str_format",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
    ],
)
