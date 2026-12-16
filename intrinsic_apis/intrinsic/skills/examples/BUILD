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
load("@com_google_protobuf//bazel:proto_library.bzl", "proto_library")

package(default_visibility = ["//visibility:public"])

proto_library(
    name = "calculate_skill_proto",
    srcs = ["calculate_skill.proto"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
        "@intrinsic_apis//intrinsic/assets/services/examples/calcserver:calc_server_proto",
    ],
)

cc_proto_library(
    name = "calculate_skill_cc_proto",
    deps = [":calculate_skill_proto"],
)

proto_library(
    name = "kv_store_get_string_skill_proto",
    srcs = ["kv_store_get_string_skill.proto"],
    deps = [
        "@com_google_protobuf//:wrappers_proto",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
    ],
)

cc_proto_library(
    name = "kv_store_get_string_skill_cc_proto",
    deps = [":kv_store_get_string_skill_proto"],
)

proto_library(
    name = "kv_store_set_string_skill_proto",
    srcs = ["kv_store_set_string_skill.proto"],
    deps = [
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_proto",
        "@intrinsic_apis//intrinsic/assets/proto/v1:resolved_dependency_proto",
    ],
)

cc_proto_library(
    name = "kv_store_set_string_skill_cc_proto",
    deps = [":kv_store_set_string_skill_proto"],
)
