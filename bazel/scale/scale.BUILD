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

# BUILD file for the SCALE installation (Spectral Compute), exposed as @scale.
# SCALE compiles unmodified CUDA for AMD GPUs; used with
# --//bazel:gpu_backend=scale to produce the CUDA reference build of the GPU
# libraries on the same AMD GPU as the HIP build. Pinned to the gfx1151
# target directory; SCALE ships one toolchain per GPU target.

load("@rules_cc//cc:defs.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

# SCALE's CUDA runtime (cudart API implementation for AMD GPUs). Linked by
# absolute path on purpose: libredscale dlopens its device-code companion
# (libredscale_<gfx>.so) relative to its own location, which Bazel's solib
# symlink would break. Keep in sync with `path` in MODULE.bazel.
cc_library(
    name = "redscale",
    linkopts = [
        "-L/opt/scale/targets/gfx1151/lib",
        "-lredscale",
        "-Wl,-rpath,/opt/scale/targets/gfx1151/lib",
    ],
)

filegroup(
    name = "nvcc",
    srcs = ["targets/gfx1151/bin/nvcc"],
)
