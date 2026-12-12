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

# BUILD file for the system ROCm 10.2 installation, exposed as @rocm.
# Used only when building with --//bazel:gpu_backend=hip.

load("@rules_cc//cc:cc_import.bzl", "cc_import")
load("@rules_cc//cc:defs.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

# HIP runtime headers for host code that includes the hipified GPU headers.
cc_library(
    name = "hip_headers",
    hdrs = glob(["include/hip/**"]),
    defines = ["__HIP_PLATFORM_AMD__"],
    includes = ["include"],
)

cc_import(
    name = "amdhip64",
    shared_library = "lib/libamdhip64.so",
)

filegroup(
    name = "hipcc",
    srcs = ["bin/hipcc"],
)

filegroup(
    name = "hipify_clang",
    srcs = ["bin/hipify-clang"],
)
