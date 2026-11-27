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

load("@amd_rocm_pip_deps//:requirements.bzl", "all_whl_requirements")
load("@amd_rocm_pip_deps_py311//:requirements.bzl", all_whl_requirements_py311 = "all_whl_requirements")
load("@amd_rocm_torch_pip_deps_py311//:requirements.bzl", all_whl_requirements_py311_torch = "all_whl_requirements")
load("@bazel_skylib//rules:write_file.bzl", "write_file")
load("@rules_pkg//pkg:tar.bzl", "pkg_tar")
load("@rules_python//python:defs.bzl", "py_binary")
load(":site_packages.bzl", "site_packages_layer")

package(default_visibility = ["//visibility:public"])

exports_files([
    "requirements_rocm_10_2.in",
    "requirements_rocm_10_2.txt",
    "requirements_rocm_10_2_py311.in",
    "requirements_rocm_10_2_py311.txt",
    "requirements_rocm_10_2_py311_torch.in",
    "requirements_rocm_10_2_py311_torch.txt",
])

py_binary(
    name = "unpack_wheels",
    srcs = ["unpack_wheels.py"],
)

# ROCm 10.2 inference stack as one image layer; images add
# PYTHONPATH=/opt/amd/site-packages. setuptools is a build-time dependency
# only.
site_packages_layer(
    name = "rocm_site_packages_layer",
    package_dir = "/opt/amd/site-packages",
    python_version = "3.12",
    wheels = [w for w in all_whl_requirements if not w.startswith("@amd_rocm_pip_deps//setuptools")],
)

# The same stack for images that run the repository's Python 3.11 (the pose
# estimator service).
site_packages_layer(
    name = "rocm_site_packages_layer_py311",
    package_dir = "/opt/amd/site-packages",
    python_version = "3.11",
    wheels = [w for w in all_whl_requirements_py311 if not w.startswith("@amd_rocm_pip_deps_py311//setuptools")],
)

# PyTorch ROCm and what the FoundationStereo model code imports, without the
# wheels rocm_site_packages_layer_py311 already holds; goes on top of that
# layer in the same directory.
_PY311_PACKAGES = [w.split("//")[1] for w in all_whl_requirements_py311] + ["setuptools:whl"]

site_packages_layer(
    name = "rocm_torch_site_packages_layer_py311",
    package_dir = "/opt/amd/site-packages",
    python_version = "3.11",
    wheels = [w for w in all_whl_requirements_py311_torch if w.split("//")[1] not in _PY311_PACKAGES],
)

# Only the ROCm 10.2 runtime (HIP, comgr, HSA) for native binaries that link
# the HIP perception kernels, e.g. the Gazebo server; images add
# LD_LIBRARY_PATH=/opt/amd/site-packages/_rocm_sdk_core/lib.
site_packages_layer(
    name = "rocm_core_layer",
    package_dir = "/opt/amd/site-packages",
    python_version = "3.11",
    wheels = [w for w in all_whl_requirements_py311 if w.endswith("//rocm_sdk_core:whl")],
)

# ONNX Runtime 1.29 reads /etc/machine-id at import and segfaults (fclose on a
# null FILE*) when the file is missing, which it is in distroless images.
write_file(
    name = "machine_id_file",
    out = "machine-id",
    content = ["00000000000000000000000000000000"],
    newline = "unix",
)

pkg_tar(
    name = "machine_id_layer",
    srcs = [":machine_id_file"],
    package_dir = "/etc",
)
