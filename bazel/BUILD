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

# Shared Bazel macros for use in external workspaces and general Bazel helpers.

load("@bazel_skylib//:bzl_library.bzl", "bzl_library")
load("@bazel_skylib//rules:common_settings.bzl", "string_flag")
load("@rules_cc//cc:defs.bzl", "cc_library")
load("//bazel:hip.bzl", "cuda_toolkit_tree")

package(default_visibility = ["//visibility:public"])

# gazelle:ignore

alias(
    name = "use_host_glib",
    actual = "//intrinsic_sdk/bazel:use_host_glib",
    tags = ["go/intrinsic-ioc-transition-tdd"],
)

alias(
    name = "zstd",
    actual = "//intrinsic_sdk/bazel:zstd",
    tags = ["go/intrinsic-ioc-transition-tdd"],
    visibility = ["//visibility:public"],
)

exports_files(glob(["content_mirror/*"]))

alias(
    name = "container_bzl",
    actual = "//intrinsic_sdk/bazel:container_bzl",
    tags = ["go/intrinsic-ioc-transition-tdd"],
)

alias(
    name = "linux_x86_64",
    actual = "//intrinsic_sdk/bazel:linux_x86_64",
    tags = ["go/intrinsic-ioc-transition-tdd"],
)

alias(
    name = "linux_arm64",
    actual = "//intrinsic_sdk/bazel:linux_arm64",
    tags = ["go/intrinsic-ioc-transition-tdd"],
)

alias(
    name = "go_gen_grpc_gateway",
    actual = "//intrinsic_sdk/bazel:go_gen_grpc_gateway",
    tags = ["go/intrinsic-ioc-transition-tdd"],
    visibility = ["//visibility:public"],
)

bzl_library(
    name = "xacro_bzl",
    srcs = ["xacro.bzl"],
)

bzl_library(
    name = "migration_locations_bzl",
    srcs = ["migration_locations.bzl"],
)

bzl_library(
    name = "cc_macros",
    srcs = ["cc_macros.bzl"],
    deps = [
        ":migration_locations_bzl",
        "@bazel_skylib//lib:paths",
        "@rules_cc//cc:core_rules",
    ],
)

bzl_library(
    name = "sh_macros",
    srcs = ["sh_macros.bzl"],
    deps = [
        "@rules_shell//shell:rules_bzl",
    ],
)

# GPU backend selection for cuda_library targets:
#   "cuda"  (default) rules_cuda with the NVIDIA toolkit;
#   "hip"   hipify-clang at build time, compiled with ROCm's hipcc;
#   "scale" the unmodified CUDA sources compiled by SCALE for AMD GPUs,
#           the CUDA reference build for validating the HIP port.
string_flag(
    name = "gpu_backend",
    build_setting_default = "cuda",
    values = [
        "cuda",
        "hip",
        "scale",
    ],
)

config_setting(
    name = "gpu_backend_hip",
    flag_values = {":gpu_backend": "hip"},
)

config_setting(
    name = "gpu_backend_scale",
    flag_values = {":gpu_backend": "scale"},
)

# Comma-separated --offload-arch list for the HIP build.
string_flag(
    name = "hip_offload_archs",
    build_setting_default = "gfx1151",
)

# CUDA toolkit root that hipify-clang parses against. Empty: the tree that
# :hipify_cuda_toolkit assembles from the rules_cuda components; set it to
# use an installed toolkit instead.
string_flag(
    name = "hipify_cuda_path",
    build_setting_default = "",
)

cuda_toolkit_tree(
    name = "hipify_cuda_toolkit",
    components = {
        "cccl": "@cuda//:cccl_all_files",
        "cudart": "@cuda//:cudart_all_files",
        "curand": "@cuda//:curand_all_files",
        "nvcc": "@cuda//:nvcc_all_files",
    },
    visibility = ["//visibility:public"],
)

cc_library(
    name = "hip_shims",
    hdrs = ["hip_shims/device_types.h"],
    includes = ["hip_shims"],
)

# Link-time interposition of hipMallocManaged/hipFree with a pool, for HIP
# builds only. alwayslink keeps the interposing symbols in the binary.
cc_library(
    name = "hip_managed_pool",
    srcs = ["hip_shims/managed_pool.cc"],
    linkopts = ["-ldl"],
    target_compatible_with = select({
        ":gpu_backend_hip": [],
        "//conditions:default": ["@platforms//:incompatible"],
    }),
    deps = [
        "@abseil-cpp//absl/base:no_destructor",
        "@rocm//:hip_headers",
    ],
    alwayslink = True,
)

cc_library(
    name = "scale_shims",
    hdrs = ["scale_shims/channel_descriptor.h"],
    includes = ["scale_shims"],
)

# SCALE per-GPU toolkit directory passed as --cuda-path; SCALE's driver cannot
# locate it from the sandboxed path of its own symlink. Matches @scale.
string_flag(
    name = "scale_toolkit_path",
    build_setting_default = "/opt/scale/targets/gfx1151",
)
