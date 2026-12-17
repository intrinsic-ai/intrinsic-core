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

# Standalone ICON examples that run locally without a Kubernetes cluster.
#
# Launch the KUKA KR6 R900-2 loopback stack (world adapter on `localhost:10000`,
# loopback HWM, and ICON server on `localhost:8128`):
#   bazel run //intrinsic_control/intrinsic/icon/standalone/examples:run_kuka_loopback
#
# Launch the KUKA KR6 R900-2 real-robot RSI stack (on an RTPC):
#   bazel run //intrinsic_control/intrinsic/icon/standalone/examples:run_kuka_rsi
#
# Then inspect or control it from another terminal, e.g.:
#   inctl icon status --address=localhost:8128

load("@rules_multirun//:defs.bzl", "command", "multirun")
load("//bazel:cc_macros.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:private"])

# Serves the composed KUKA KR6 R900-2 world via `ObjectWorldService` on
# `localhost:10000`, shared by `run_kuka_loopback` and `run_kuka_rsi`.
command(
    name = "world_adapter_kuka_kr6_r900_2_cmd",
    testonly = True,
    arguments = [
        "--world_gzf_file=$(rootpath //intrinsic_control/intrinsic/icon/standalone:kuka_kr6_test_world.gzf)",
        "--world_id=world",
        "--listen_address=localhost:10000",
    ],
    command = "//intrinsic_control/intrinsic/icon/standalone:scene_object_world_adapter_main",
    data = [
        "//intrinsic_control/intrinsic/icon/standalone:kuka_kr6_test_world.gzf",
    ],
)

# Runs the generic loopback HWM in non-realtime mode without a cluster.
command(
    name = "kuka_loopback_hwm_cmd",
    arguments = [
        "--module_config_file=$(rootpath :kuka_loopback_hwm_config.pbtxt)",
        "--norealtime",
        "--logger_connection_timeout=0s",
    ],
    command = "//intrinsic_control/intrinsic/icon/hardware_modules/loopback:loopback_hardware_module_main",
    data = [
        ":kuka_loopback_hwm_config.pbtxt",
    ],
)

# Runs `generic_icon_machine_server` on port `8128` against the local world
# adapter and loopback HWM.
command(
    name = "kuka_loopback_icon_server_cmd",
    arguments = [
        "--config_pbtxt_file=$(rootpath :kuka_loopback_icon_config.pbtxt)",
        "--icon_server_port=8128",
        "--resource_id=robot",
        "--non_realtime",
        # Avoids cluster DNS wait when `DataLogger` is absent.
        "--nouse_runtime_asset_fallback",
    ],
    command = "//intrinsic_control/intrinsic/icon/server:generic_icon_machine_server",
    data = [
        ":kuka_loopback_icon_config.pbtxt",
    ],
    environment = {
        # Prevent host proxies from intercepting localhost gRPC traffic.
        "no_grpc_proxy": "localhost,127.0.0.1",
        "no_proxy": "localhost,127.0.0.1",
    },
)

# Launches the world adapter, loopback HWM, and ICON server together.
multirun(
    name = "run_kuka_loopback",
    testonly = True,
    buffer_output = False,
    commands = [
        ":kuka_loopback_hwm_cmd",
        ":kuka_loopback_icon_server_cmd",
        ":world_adapter_kuka_kr6_r900_2_cmd",
    ],
    jobs = 0,
)

# Runs `kuka_rsi_hal_module_main` in realtime mode on an RTPC without a cluster.
command(
    name = "kuka_rsi_hwm_cmd",
    arguments = [
        "--module_config_file=$(rootpath :kuka_rsi_hwm_config.pbtxt)",
        "--realtime",
        "--logger_connection_timeout=0s",
    ],
    command = "//intrinsic_control/intrinsic/icon/hardware_modules/kuka_rsi:kuka_rsi_hal_module_main",
    data = [
        ":kuka_rsi_hwm_config.pbtxt",
    ],
)

# Runs `generic_icon_machine_server` on port `8128` against the local world
# adapter and real KUKA RSI HWM.
command(
    name = "kuka_rsi_icon_server_cmd",
    arguments = [
        "--config_pbtxt_file=$(rootpath :kuka_rsi_icon_config.pbtxt)",
        "--icon_server_port=8128",
        "--resource_id=robot",
        # Avoids cluster DNS wait when `DataLogger` is absent.
        "--nouse_runtime_asset_fallback",
    ],
    command = "//intrinsic_control/intrinsic/icon/server:generic_icon_machine_server",
    data = [
        ":kuka_rsi_icon_config.pbtxt",
    ],
    environment = {
        # Prevent host proxies from intercepting localhost gRPC traffic.
        "no_grpc_proxy": "localhost,127.0.0.1",
        "no_proxy": "localhost,127.0.0.1",
    },
)

# Launches the world adapter, real KUKA RSI HWM, and ICON server together.
multirun(
    name = "run_kuka_rsi",
    testonly = True,
    buffer_output = False,
    commands = [
        ":kuka_rsi_hwm_cmd",
        ":kuka_rsi_icon_server_cmd",
        ":world_adapter_kuka_kr6_r900_2_cmd",
    ],
    jobs = 0,
)

# Robot-agnostic GTest fixture for standalone ICON integration tests.
cc_library(
    name = "standalone_icon_test_fixture",
    testonly = True,
    srcs = ["standalone_icon_test_fixture.cc"],
    hdrs = ["standalone_icon_test_fixture.h"],
    data = [
        "//intrinsic_control/intrinsic/icon/server:generic_icon_machine_server",
        "//intrinsic_control/intrinsic/icon/standalone:scene_object_world_adapter_main",
    ],
    deps = [
        "//intrinsic/production/external/tsl:net",
        "//intrinsic/util:file_helpers",
        "//intrinsic/util:subprocess",
        "//intrinsic_control/intrinsic/icon/actions:point_to_point_move_info",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/cc_client:client_utils",
        "//intrinsic_control/intrinsic/icon/cc_client:condition",
        "//intrinsic_control/intrinsic/icon/cc_client:session",
        "//intrinsic_control/intrinsic/icon/common:id_types",
        "//intrinsic_control/intrinsic/icon/interprocess/shared_memory_manager/testing:unique_segment_name",
        "//intrinsic_sdk/intrinsic/util/grpc:channel",
        "//intrinsic_sdk/intrinsic/util/grpc:connection_params",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/proto:get_text_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/log:check",
        "@abseil-cpp//absl/memory",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_google_googletest//:gtest",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_cc_proto",
        # Required so `SetExpandedTextProto` can unpack `google.protobuf.Any` part configs when patching `IconMainConfig`.
        "@intrinsic_apis//intrinsic/icon/control/parts/hal/adio_part:hal_adio_part_config_cc_proto",  # buildcleaner: keep
        "@intrinsic_apis//intrinsic/icon/control/parts/hal/arm_part:hal_arm_part_config_cc_proto",  # buildcleaner: keep
        "@intrinsic_apis//intrinsic/icon/server/config:icon_main_config_cc_proto",
        "@or_tools//ortools/base:file",
        "@or_tools//ortools/base:temp_path",
    ],
)

# End-to-end test for the KUKA KR6 R900-2 loopback stack.
cc_test(
    name = "kuka_loopback_integration_test",
    size = "medium",
    srcs = ["kuka_loopback_integration_test.cc"],
    data = [
        ":kuka_loopback_hwm_config.pbtxt",
        ":kuka_loopback_icon_config.pbtxt",
        "//intrinsic_control/intrinsic/icon/hardware_modules/loopback:loopback_hardware_module_main",
        "//intrinsic_control/intrinsic/icon/standalone:kuka_kr6_test_world.gzf",
    ],
    env = {
        "no_grpc_proxy": "localhost,127.0.0.1",
        "no_proxy": "localhost,127.0.0.1",
    },
    tags = [
        # ICON shared memory and `mlockall` are incompatible with ASan/MSan.
        "noasan",
        "nomsan",
    ],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":standalone_icon_test_fixture",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/cc_client:operational_status",
        "//intrinsic_control/intrinsic/icon/cc_client:robot_config",
        "//intrinsic_control/intrinsic/icon/utils:arm_utils",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/proto:generic_part_config_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
    ],
)

# End-to-end test for the KUKA KR6 R900-2 RSI stack against `kuka_rsi_loopback`.
cc_test(
    name = "kuka_rsi_integration_test",
    size = "medium",
    srcs = ["kuka_rsi_integration_test.cc"],
    data = [
        ":kuka_rsi_hwm_config.pbtxt",
        ":kuka_rsi_icon_config.pbtxt",
        "//intrinsic_control/intrinsic/icon/hardware_modules/kuka_rsi:kuka_rsi_hal_module_main",
        "//intrinsic_control/intrinsic/icon/hardware_modules/kuka_rsi:kuka_rsi_loopback",
        "//intrinsic_control/intrinsic/icon/standalone:kuka_kr6_test_world.gzf",
    ],
    env = {
        "no_grpc_proxy": "localhost,127.0.0.1",
        "no_proxy": "localhost,127.0.0.1",
    },
    # Real-time 4 ms UDP RSI cycle timing can occasionally miss under CI load.
    flaky = 1,
    tags = [
        # ICON shared memory and `mlockall` are incompatible with ASan/MSan.
        "noasan",
        "nomsan",
    ],
    visibility = ["//intrinsic_control:__pkg__"],
    deps = [
        ":standalone_icon_test_fixture",
        "//intrinsic/production/external/tsl:net",
        "//intrinsic/util:file_helpers",
        "//intrinsic_control/intrinsic/icon/cc_client:client",
        "//intrinsic_control/intrinsic/icon/cc_client:operational_status",
        "//intrinsic_control/intrinsic/icon/cc_client:robot_config",
        "//intrinsic_control/intrinsic/icon/hal:hardware_module_config_cc_proto",
        "//intrinsic_control/intrinsic/icon/hardware_modules/kuka_rsi:kuka_rsi_cc_proto",
        "//intrinsic_control/intrinsic/icon/utils:arm_utils",
        "//intrinsic_sdk/intrinsic/eigenmath",
        "//intrinsic_sdk/intrinsic/eigenmath:matchers",
        "//intrinsic_sdk/intrinsic/util/path_resolver",
        "//intrinsic_sdk/intrinsic/util/proto:get_text_proto",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:status_matchers",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@abseil-cpp//absl/types:span",
        "@com_google_cel_cpp//internal:testing_no_main",
        "@com_google_googletest//:gtest_main",
        "@intrinsic_apis//intrinsic/icon/proto:generic_part_config_cc_proto",
        "@intrinsic_apis//intrinsic/icon/proto:part_status_cc_proto",
        "@or_tools//ortools/base:file",
    ],
)

# Exported via `required_targets.txt` because both launchers are `testonly`.
filegroup(
    name = "standalone_examples_core",
    testonly = True,
    srcs = [
        ":run_kuka_loopback",
        ":run_kuka_rsi",
    ],
)
