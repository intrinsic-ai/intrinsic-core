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

"""One NVIDIA redistributable archive per repository, so Bazel fetches components in parallel."""

def _impl(rctx):
    filename = rctx.attr.url.split("/")[-1]
    rctx.download_and_extract(
        url = rctx.attr.url,
        # Keep the `<component>/` directory, although the repository holds only one component.
        # The package name is the in-image path: //intrinsic/ml packs the files at their
        # repository-relative paths (/cuda_cudart/lib, /cuda_nvcc), and cuda_defs.bzl builds
        # LD_LIBRARY_PATH from the package name.
        output = rctx.attr.component,
        sha256 = rctx.attr.sha256,
        type = "zip" if filename.endswith(".zip") else "tar.xz",
        strip_prefix = filename.removesuffix(".tar.xz").removesuffix(".zip"),
    )
    rctx.template(
        rctx.attr.component + "/BUILD.bazel",
        rctx.attr._build_tpl,
        {"%{component_name}%": rctx.attr.component},
    )
    return rctx.repo_metadata(reproducible = True)

nvidia_redist_component = repository_rule(
    implementation = _impl,
    attrs = {
        "component": attr.string(mandatory = True),
        "sha256": attr.string(mandatory = True),
        "url": attr.string(mandatory = True),
        "_build_tpl": attr.label(
            default = Label("//intrinsic/production/external/nvidia_libs/private:BUILD.nvidia_lib.tpl"),
            allow_single_file = True,
        ),
    },
)
