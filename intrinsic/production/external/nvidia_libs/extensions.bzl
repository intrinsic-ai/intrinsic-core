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

"""
Bazel module extension for NVIDIA CUDA and CUDNN libraries.

Each `cuda_libs` and `cudnn_libs` component is its own repository, `<name>_<component>`, so Bazel
fetches the archives in parallel. Run `bazel mod tidy` to update the `use_repo` list.

Example usage in MODULE.bazel:
nvidia_libs_ext = use_extension(
    "//intrinsic/production/external/nvidia_libs:extensions.bzl",
    "nvidia_libs_ext",
)
nvidia_libs_ext.cuda_libs(
    name = "cuda_redist_for_tf",
    components = [
        "cuda_cudart",
        "cuda_nvcc",
        "libcublas",
        "libcufft",
        "libcusolver",
        "libcusparse",
        "libnvjitlink",
    ],
    cuda_version = "12.5.1",
    manifest_sha256 = "7ab9c76014ae4907fa1b51738af599607a5fd8ca3a5c4bb4c3b31338cc642a93",
)
nvidia_libs_ext.cudnn_libs(
    name = "cudnn_redist_for_tf",
    components = ["cudnn"],
    cudnn_cuda_version = "12",
    cudnn_version = "9.3.0",
    manifest_sha256 = "d17d9a7878365736758550294f03e633a0b023bec879bf173349bfb34781972e",
)
nvidia_libs_ext.nccl_libs(
    name = "nccl_redist_for_tf",
    cuda_version = "12.4",
    nccl_version = "2.27.7",
    sha256 = "944e1ba3a5ca9bbd449bbaed9796626122670e58dea3031837a3910a90ffd5ee",
)
use_repo(
    nvidia_libs_ext,
    "cuda_redist_for_tf_cuda_cudart",
    "cuda_redist_for_tf_cuda_nvcc",
    "cuda_redist_for_tf_libcublas",
    "cuda_redist_for_tf_libcufft",
    "cuda_redist_for_tf_libcusolver",
    "cuda_redist_for_tf_libcusparse",
    "cuda_redist_for_tf_libnvjitlink",
    "cudnn_redist_for_tf_cudnn",
    "nccl_redist_for_tf",
)
"""

load("//intrinsic/production/external/nvidia_libs/private:nccl_from_redist.bzl", "nccl_from_redist")
load("//intrinsic/production/external/nvidia_libs/private:nvidia_redist_component.bzl", "nvidia_redist_component")

_CUDA_BASE_URL = "https://developer.download.nvidia.com/compute/cuda/redist/"
_CUDNN_BASE_URL = "https://developer.download.nvidia.com/compute/cudnn/redist/"

def _read_manifest(module_ctx, base_url, version, sha256, prefix):
    # The extension reads the manifest, because only the extension can declare one repository per
    # component, and Bazel fetches separate repositories in parallel. Each evaluation of the
    # extension thus needs the manifest. The manifest is a small JSON file pinned by SHA-256, so
    # the repository cache serves it after the first download.
    url = base_url + "redistrib_%s.json" % version
    out = "%s_redistrib_%s.json" % (prefix, version)

    # With the URL as canonical ID, a new version with a stale manifest_sha256 fails. Without it,
    # the repository cache serves the old manifest that matches the stale checksum.
    module_ctx.download(url = url, output = out, sha256 = sha256, canonical_id = url)
    return json.decode(module_ctx.read(out))

def _claim_repo(repos, repo, owner):
    if repo in repos:
        fail("nvidia_libs_ext: %s and %s declare the same repository '%s'" % (repos[repo], owner, repo))
    repos[repo] = owner

def _declare_components(repos, name, release, base_url, manifest, components, platform_key, variant = None):
    for component in components:
        what = "%s component '%s'" % (release, component)
        data = manifest.get(component)
        if not data:
            fail("nvidia_libs_ext: %s is not in the manifest" % what)
        data = data.get(platform_key)
        if not data:
            fail("nvidia_libs_ext: %s has no archive for platform '%s'" % (what, platform_key))
        if variant:
            data = data.get(variant)
            if not data:
                fail("nvidia_libs_ext: %s has no variant '%s' for platform '%s'" % (what, variant, platform_key))
        if not data.get("relative_path") or not data.get("sha256"):
            fail("nvidia_libs_ext: %s has no 'relative_path' or 'sha256' for platform '%s'" % (what, platform_key))
        repo = "%s_%s" % (name, component)
        _claim_repo(repos, repo, "component '%s' of tag '%s'" % (component, name))
        nvidia_redist_component(
            name = repo,
            component = component,
            sha256 = data["sha256"],
            url = base_url + data["relative_path"],
        )

def _nvidia_libs_ext_impl(module_ctx):
    """Implementation of the nvidia_libs_ext module extension."""
    repos = {}  # Repository name -> the tag that declares it, to report duplicates.
    for module in module_ctx.modules:
        for tag in module.tags.cuda_libs:
            manifest = _read_manifest(module_ctx, _CUDA_BASE_URL, tag.cuda_version, tag.manifest_sha256, "cuda")
            _declare_components(
                repos = repos,
                name = tag.name,
                release = "CUDA " + tag.cuda_version,
                base_url = _CUDA_BASE_URL,
                manifest = manifest,
                components = tag.components,
                platform_key = "%s-%s" % (tag.os_name, tag.arch),
            )

        for tag in module.tags.cudnn_libs:
            manifest = _read_manifest(module_ctx, _CUDNN_BASE_URL, tag.cudnn_version, tag.manifest_sha256, "cudnn")
            _declare_components(
                repos = repos,
                name = tag.name,
                release = "cuDNN " + tag.cudnn_version,
                base_url = _CUDNN_BASE_URL,
                manifest = manifest,
                components = tag.components,
                platform_key = "%s-%s" % (tag.os_name, tag.arch),
                variant = "cuda" + tag.cudnn_cuda_version,
            )

        for tag in module.tags.nccl_libs:
            _claim_repo(repos, tag.name, "nccl_libs tag '%s'" % tag.name)
            nccl_from_redist(
                name = tag.name,
                arch = tag.arch,
                cuda_version = tag.cuda_version,
                nccl_version = tag.nccl_version,
                sha256 = tag.sha256,
            )

    return module_ctx.extension_metadata(
        # The repositories depend only on the tags and on the pinned manifests, so the lockfile
        # does not need to store them.
        reproducible = True,
        # Lets `bazel mod tidy` keep the use_repo list in sync with the components. "all" is
        # correct because only the root module uses this extension.
        root_module_direct_deps = "all",
        root_module_direct_dev_deps = [],
    )

_cuda_libs_tag = tag_class(
    attrs = {
        "arch": attr.string(default = "x86_64", doc = "Architecture (e.g., x86_64)."),
        "components": attr.string_list(mandatory = True, doc = "List of CUDA components to download."),
        "cuda_version": attr.string(mandatory = True, doc = "NVIDIA CUDA version, e.g., '12.6.2'"),
        "manifest_sha256": attr.string(mandatory = True, doc = "The SHA256 checksum of the redistrib JSON manifest."),
        "name": attr.string(mandatory = True, doc = "Prefix for the CUDA repositories. Each component is the repository '<name>_<component>'."),
        "os_name": attr.string(default = "linux", doc = "OS name, e.g., 'linux'."),
    },
)

_cudnn_libs_tag = tag_class(
    attrs = {
        "arch": attr.string(default = "x86_64", doc = "Architecture (e.g., x86_64)."),
        "components": attr.string_list(mandatory = True, doc = "List of CUDNN components to download."),
        "cudnn_cuda_version": attr.string(default = "12", doc = "The CUDA major version variant for CUDNN."),
        "cudnn_version": attr.string(mandatory = True, doc = "NVIDIA CUDNN version, e.g., '8.9.7'"),
        "manifest_sha256": attr.string(mandatory = True, doc = "The SHA256 checksum of the redistrib JSON manifest."),
        "name": attr.string(mandatory = True, doc = "Prefix for the CUDNN repositories. Each component is the repository '<name>_<component>'."),
        "os_name": attr.string(default = "linux", doc = "OS name, e.g., 'linux'."),
    },
)

_nccl_libs_tag = tag_class(
    attrs = {
        "arch": attr.string(default = "x86_64", doc = "Architecture (e.g., x86_64)."),
        "cuda_version": attr.string(mandatory = True, doc = "The target CUDA version, e.g., '12.9'. Provide only <major>.<minor> version number"),
        "name": attr.string(mandatory = True, doc = "Name for the NCCL repository."),
        "nccl_version": attr.string(mandatory = True, doc = "NVIDIA NCCL version, e.g., '2.27.5'"),
        "sha256": attr.string(mandatory = True, doc = "The SHA256 checksum of the NCCL .txz archive."),
    },
)

nvidia_libs_ext = module_extension(
    implementation = _nvidia_libs_ext_impl,
    tag_classes = {
        "cuda_libs": _cuda_libs_tag,
        "cudnn_libs": _cudnn_libs_tag,
        "nccl_libs": _nccl_libs_tag,
    },
)
