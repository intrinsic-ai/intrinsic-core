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
load("//bazel:protos.bzl", "proto_library")
load("//bazel:python.bzl", "py_library", "py_test")
load("//intrinsic_sdk/intrinsic/skills/build_defs:skill.bzl", "py_skill", "skill_manifest")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_proto_library")

package(default_visibility = ["//visibility:public"])

proto_library(
    name = "move_to_contact_proto",
    srcs = ["move_to_contact.proto"],
    deps = [
        ":contact_stiffness_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/math/proto:vector3_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ],
)

cc_proto_library(
    name = "move_to_contact_cc_proto",
    deps = [":move_to_contact_proto"],
)

py_proto_library(
    name = "move_to_contact_proto_py_pb2",
    deps = [":move_to_contact_proto"],
)

proto_library(
    name = "insert_with_pattern_search_proto",
    srcs = ["insert_with_pattern_search.proto"],
    deps = [
        ":contact_stiffness_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/icon/proto/v1:field_metadata_proto",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_proto",
    ],
)

proto_library(
    name = "contact_stiffness_proto",
    srcs = ["contact_stiffness.proto"],
)

py_proto_library(
    name = "contact_stiffness_py_pb2",
    deps = [":contact_stiffness_proto"],
)

cc_proto_library(
    name = "contact_stiffness_cc_proto",
    deps = [":contact_stiffness_proto"],
)

go_proto_library(
    name = "contact_stiffness_go_proto",
    importpath = "intrinsic/manipulation/skills/force/contact_stiffness_go_proto",
    protos = [":contact_stiffness_proto"],
)

proto_library(
    name = "force_skill_params_proto",
    srcs = ["force_skill_params.proto"],
)

cc_proto_library(
    name = "force_skill_params_cc_proto",
    deps = [":force_skill_params_proto"],
)

go_proto_library(
    name = "force_skill_params_go_proto",
    importpath = "intrinsic/manipulation/skills/force/force_skill_params_go_proto",
    protos = [":force_skill_params_proto"],
)

py_proto_library(
    name = "force_skill_params_py_pb2",
    deps = [":force_skill_params_proto"],
)

cc_proto_library(
    name = "insert_with_pattern_search_cc_proto",
    deps = [":insert_with_pattern_search_proto"],
)

py_proto_library(
    name = "insert_with_pattern_search_py_pb2",
    deps = [":insert_with_pattern_search_proto"],
)

skill_manifest(
    name = "insert_with_pattern_search_manifest",
    src = "insert_with_pattern_search_manifest.textproto",
    deps = [":insert_with_pattern_search_proto"],
)

py_skill(
    name = "insert_with_pattern_search_skill",
    manifest = "insert_with_pattern_search_manifest",
    deps = [
        ":insert_with_pattern_search",
        ":insert_with_pattern_search_py_pb2",
    ],
)

py_library(
    name = "insert_with_pattern_search",
    srcs = ["insert_with_pattern_search.py"],
    data = [
        ":insert_with_pattern_search_manifest",
    ],
    deps = [
        ":contact_stiffness_params",
        ":insert_with_pattern_search_py_pb2",
        ":utils",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_utils",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_impedance_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:stop_utils",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_admittance_utils",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils_py",
        "//intrinsic_control/intrinsic/icon/python:cancelation",
        "//intrinsic_control/intrinsic/icon/python:create_action_utils",
        "//intrinsic_control/intrinsic/icon/python:icon",
        "//intrinsic_sdk/intrinsic/assets:id_utils_py",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface",
        "//intrinsic_sdk/intrinsic/util:decorators",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@intrinsic_apis//intrinsic/math/proto:vector3_py_pb2",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_py_pb2",
    ],
)

py_test(
    name = "insert_with_pattern_search_test",
    timeout = "long",
    srcs = ["insert_with_pattern_search_test.py"],
    data = [
        ":insert_with_pattern_search_manifest",
        "//intrinsic/skills/apps/test_data:ur5e_world",
    ],
    shard_count = 5,
    deps = [
        ":contact_stiffness_params",
        ":contact_stiffness_py_pb2",
        ":insert_with_pattern_search",
        ":insert_with_pattern_search_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_action_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:cartesian_admittance_utils",
        "//intrinsic_control/intrinsic/icon/actions:stop_utils",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_admittance_action_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:trajectory_admittance_utils",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils_py",
        "//intrinsic_control/intrinsic/icon/proto:matrix_conversions",
        "//intrinsic_control/intrinsic/icon/python:icon",
        "//intrinsic_control/intrinsic/icon/python/testing:channel_fake",
        "//intrinsic_control/intrinsic/icon/python/testing:icon_fake",
        "//intrinsic_runtime/intrinsic/world/python/testing:fake_world_service",
        "//intrinsic_sdk/intrinsic/skills/python:skill_canceller",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/testing:skill_test_utils",
        "//intrinsic_sdk/intrinsic/solutions/testing:compare",
        "//intrinsic_sdk/intrinsic/util/grpc:connection",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_py_pb2_grpc",
        "//intrinsic_sdk/intrinsic/world/python:object_world_client",
        "//intrinsic_sdk/intrinsic/world/python:object_world_ids",
        "@ai_intrinsic_sdks_pip_deps//hypothesis",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@ai_intrinsic_sdks_pip_deps//timeout_decorator",
        "@com_github_grpc_grpc//src/python/grpcio/grpc:grpcio",
        "@com_google_absl_py//absl/testing:absltest",
        "@com_google_absl_py//absl/testing:parameterized",
        "@com_google_protobuf//:protobuf_python",
        "@intrinsic_apis//intrinsic/assets/proto/v1:grpc_connection_py_pb2",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_py_pb2",
        "@intrinsic_apis//intrinsic/icon/actions:tare_force_torque_sensor_py_pb2",
        "@intrinsic_apis//intrinsic/icon/control/parts/hal/force_torque_sensor_part:hal_force_torque_sensor_part_config_py_pb2",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto/v1:service_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto/v1:types_py_pb2",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_py_pb2",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_py_pb2",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_py_pb2",
        "@rules_python//python/runfiles",
    ],
)

skill_manifest(
    name = "move_to_contact_manifest",
    src = "move_to_contact_manifest.textproto",
    deps = [":move_to_contact_proto"],
)

py_skill(
    name = "move_to_contact_skill",
    manifest = "move_to_contact_manifest",
    deps = [
        ":move_to_contact",
        ":move_to_contact_proto_py_pb2",
    ],
)

py_library(
    name = "move_to_contact",
    srcs = ["move_to_contact.py"],
    deps = [
        ":contact_stiffness_py_pb2",
        ":move_to_contact_proto_py_pb2",
        ":utils",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_utils",
        "//intrinsic_control/intrinsic/icon/actions:stop_utils",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:controller_params_py_pb2",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:force_primitives_py_pb2",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils_py",
        "//intrinsic_control/intrinsic/icon/python:cancelation",
        "//intrinsic_control/intrinsic/icon/python:create_action_utils",
        "//intrinsic_control/intrinsic/icon/python:icon",
        "//intrinsic_control/intrinsic/icon/python:icon_logging",
        "//intrinsic_sdk/intrinsic/logging/proto:log_item_py_pb2",
        "//intrinsic_sdk/intrinsic/math/python:data_types",
        "//intrinsic_sdk/intrinsic/math/python:proto_conversion",
        "//intrinsic_sdk/intrinsic/platform/pubsub/python:pubsub",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface",
        "//intrinsic_sdk/intrinsic/util:decorators",
        "//intrinsic_sdk/intrinsic/world/python:object_world_client",
        "//intrinsic_sdk/intrinsic/world/python:object_world_resources",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_py_pb2",
    ],
)

py_library(
    name = "contact_stiffness_params",
    srcs = ["contact_stiffness_params.py"],
    deps = [":contact_stiffness_py_pb2"],
)

py_test(
    name = "contact_stiffness_params_test",
    srcs = ["contact_stiffness_params_test.py"],
    deps = [
        ":contact_stiffness_params",
        ":contact_stiffness_py_pb2",
        "@com_google_absl_py//absl/testing:absltest",
        "@com_google_absl_py//absl/testing:parameterized",
    ],
)

py_test(
    name = "move_to_contact_test",
    timeout = "moderate",
    srcs = ["move_to_contact_test.py"],
    data = [
        ":move_to_contact_manifest",
        "//intrinsic/skills/apps/test_data:ur5e_world",
    ],
    flaky = True,  # TODO: b/506851417 - Remove once the test is fixed.
    shard_count = 5,
    deps = [
        ":move_to_contact",
        ":move_to_contact_proto_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:force_primitive_py_pb2",
        "//intrinsic_control/intrinsic/icon/actions:stop_utils",
        "//intrinsic_control/intrinsic/icon/control/primitives/force_control/proto:controller_params_py_pb2",
        "//intrinsic_control/intrinsic/icon/equipment:resolved_dependency_utils_py",
        "//intrinsic_control/intrinsic/icon/python:icon",
        "//intrinsic_control/intrinsic/icon/python:icon_logging",
        "//intrinsic_control/intrinsic/icon/python/testing:channel_fake",
        "//intrinsic_control/intrinsic/icon/python/testing:icon_fake",
        "//intrinsic_runtime/intrinsic/world/python/testing:fake_world_service",
        "//intrinsic_sdk/intrinsic/logging/proto:log_item_py_pb2",
        "//intrinsic_sdk/intrinsic/math/python:data_types",
        "//intrinsic_sdk/intrinsic/math/python:proto_conversion",
        "//intrinsic_sdk/intrinsic/skills/python:skill_canceller",
        "//intrinsic_sdk/intrinsic/skills/python:skill_interface",
        "//intrinsic_sdk/intrinsic/skills/testing:skill_test_utils",
        "//intrinsic_sdk/intrinsic/solutions/testing:compare",
        "//intrinsic_sdk/intrinsic/util/grpc:connection",
        "//intrinsic_sdk/intrinsic/util/status:status_exception",
        "//intrinsic_sdk/intrinsic/util/status:status_matcher",
        "//intrinsic_sdk/intrinsic/world/proto:object_world_service_py_pb2_grpc",
        "//intrinsic_sdk/intrinsic/world/python:object_world_client",
        "//intrinsic_sdk/intrinsic/world/python:object_world_ids",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@com_github_grpc_grpc//src/python/grpcio/grpc:grpcio",
        "@com_google_absl_py//absl/testing:absltest",
        "@com_google_absl_py//absl/testing:parameterized",
        "@com_google_protobuf//:protobuf_python",
        "@intrinsic_apis//intrinsic/assets/proto/v1:grpc_connection_py_pb2",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_py_pb2",
        "@intrinsic_apis//intrinsic/icon/actions:tare_force_torque_sensor_py_pb2",
        "@intrinsic_apis//intrinsic/icon/control/parts/hal/force_torque_sensor_part:hal_force_torque_sensor_part_config_py_pb2",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:streaming_output_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto/v1:service_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto/v1:types_py_pb2",
        "@intrinsic_apis//intrinsic/kinematics/types:joint_limits_py_pb2",
        "@intrinsic_apis//intrinsic/math/proto:vector3_py_pb2",
        "@intrinsic_apis//intrinsic/skills/proto:footprint_py_pb2",
        "@intrinsic_apis//intrinsic/world/proto:object_world_refs_py_pb2",
        "@rules_python//python/runfiles",
    ],
)

py_library(
    name = "utils",
    srcs = ["utils.py"],
    deps = [
        "//intrinsic_control/intrinsic/icon/control/algorithms/python:directional_stiffness",
        "//intrinsic_control/intrinsic/icon/control/algorithms/python:overdamping",
        "//intrinsic_sdk/intrinsic/math/python:data_types",
        "//intrinsic_sdk/intrinsic/math/python:proto_conversion",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_py_pb2",
    ],
)

py_test(
    name = "utils_test",
    srcs = ["utils_test.py"],
    deps = [
        ":utils",
        "//intrinsic_sdk/intrinsic/math/python:data_types",
        "//intrinsic_sdk/intrinsic/solutions/testing:compare",
        "@ai_intrinsic_sdks_pip_deps//hypothesis",
        "@ai_intrinsic_sdks_pip_deps//numpy",
        "@com_google_absl_py//absl/testing:absltest",
        "@com_google_absl_py//absl/testing:parameterized",
        "@intrinsic_apis//intrinsic/icon/equipment:force_control_settings_py_pb2",
        "@intrinsic_apis//intrinsic/icon/proto:cart_space_py_pb2",
    ],
)
