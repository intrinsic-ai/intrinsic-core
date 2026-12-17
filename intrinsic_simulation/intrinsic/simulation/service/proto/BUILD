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

# Protos for the simulation service.

load("//bazel:cc_macros.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "conversions",
    srcs = ["conversions.cc"],
    hdrs = ["conversions.h"],
    deps = [
        "//intrinsic_simulation/intrinsic/simulation/service/proto/first_party:simulation_service_cc_proto",
        "//intrinsic_simulation/intrinsic/simulation/simulator/proto/v1:simulator_control_service_cc_proto",
        "@intrinsic_apis//intrinsic/simulation/service/proto/v1:simulation_service_cc_proto",
    ],
)
