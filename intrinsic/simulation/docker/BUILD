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

load("@rules_oci//oci:defs.bzl", "oci_image")
load("@rules_pkg//:pkg.bzl", "pkg_tar")
load("//intrinsic_sdk/bazel:cc_oci_image.bzl", "cc_oci_image")
load("//intrinsic_sdk/bazel:container.bzl", "container_image")

package(
    default_visibility = ["//visibility:public"],
)

# When GL and X libraries are installed from apt package layer, the following
# symlinks are not created automatically. But they are required for Python
# graphics libraries to load correctly.
_GL_SYMLINKS = {
    "libEGL.so": "libEGL.so.1",
    "libGL.so": "libGL.so.1",
    "libGLX.so": "libGLX.so.0",
    "libX11.so": "libX11.so.6",
    "libXext.so": "libXext.so.6",
    "libXfixes.so": "libXfixes.so.3",
    "libXrender.so": "libXrender.so.1",
}

pkg_tar(
    name = "gl_symlinks",
    symlinks = select({
        "@platforms//cpu:aarch64": {
            "/usr/lib/aarch64-linux-gnu/" + link: target
            for link, target in _GL_SYMLINKS.items()
        },
        "@platforms//cpu:x86_64": {
            "/usr/lib/x86_64-linux-gnu/" + link: target
            for link, target in _GL_SYMLINKS.items()
        },
    }),
)

# Gzserver uses a custom base image to support sensor rendering on non-GPU hosts.
# TODO(b/458481026): Drop this image once mesa llvmpipe is available in the
# bazel build.
oci_image(
    name = "bullseye_mesa_base_image",
    architecture = select({
        "@platforms//cpu:aarch64": "arm64",
        "@platforms//cpu:x86_64": "amd64",
    }),
    entrypoint = [],
    os = "linux",
    tars = [
        "@bullseye_mesa//:packages",
        ":gl_symlinks",
    ],
)

container_image(
    name = "bullseye_mesa_with_zenoh",
    base = ":bullseye_mesa_base_image",
    entrypoint = [
        "/dumb-init",
        "--",
    ],
    files = ["@dumb-init"],
)

# The same base with Debian trixie's Mesa 25 (radeonsi) for AMD GPUs: the
# bullseye Mesa predates the Ryzen AI iGPUs and cannot create a screen on them.
oci_image(
    name = "trixie_mesa_base_image",
    architecture = "amd64",
    entrypoint = [],
    os = "linux",
    tars = [
        "@trixie_mesa//:packages",
        ":gl_symlinks",
    ],
)

container_image(
    name = "trixie_mesa_with_zenoh",
    base = ":trixie_mesa_base_image",
    entrypoint = [
        "/dumb-init",
        "--",
    ],
    # The server links the HIP perception kernels in this configuration.
    env = {"LD_LIBRARY_PATH": "/opt/amd/site-packages/_rocm_sdk_core/lib"},
    files = ["@dumb-init"],
    tars = ["//bazel/rocm:rocm_core_layer"],
)

# The gzserver base: the trixie Mesa on AMD GPUs, bullseye otherwise.
alias(
    name = "mesa_with_zenoh",
    actual = select({
        "//bazel:gpu_backend_hip": ":trixie_mesa_with_zenoh",
        "//conditions:default": ":bullseye_mesa_with_zenoh",
    }),
)

cc_oci_image(
    name = "gzserver-proxy-oci-image",
    binary = "//intrinsic/simulation/gazebo/grpc_proxy:proxy_server_main",
    data_path = "/",
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)
