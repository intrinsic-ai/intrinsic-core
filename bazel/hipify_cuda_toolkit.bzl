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

"""CUDA toolkit directory for hipify-clang, assembled from rules_cuda's components."""

def _hipify_cuda_toolkit_impl(rctx):
    components = {
        "cccl": rctx.attr.cccl,
        "cudart": rctx.attr.cudart,
        "curand": rctx.attr.curand,
        "nvcc": rctx.attr.nvcc,
    }
    roots = {name: rctx.path(label).dirname.get_child(name) for name, label in components.items()}

    # hipify-clang's --cuda-path expects the layout of an installed toolkit;
    # rules_cuda keeps each redistributable component in its own repository.
    for root in roots.values():
        for source, destination in [("include", "include"), ("lib", "lib64")]:
            directory = root.get_child(source)
            if not directory.exists:
                continue
            for entry in directory.readdir():
                target = destination + "/" + entry.basename
                if not rctx.path(target).exists:
                    rctx.symlink(entry, target)
    rctx.symlink(roots["nvcc"].get_child("bin"), "bin")
    rctx.symlink(roots["nvcc"].get_child("nvvm"), "nvvm")
    rctx.symlink(roots["cudart"].get_child("version.json"), "version.json")
    rctx.file("BUILD.bazel", "")
    rctx.file("path.bzl", "HIPIFY_CUDA_PATH = \"%s\"\n" % rctx.path("."))

hipify_cuda_toolkit = repository_rule(
    implementation = _hipify_cuda_toolkit_impl,
    attrs = {
        "cccl": attr.label(mandatory = True, doc = "BUILD file of the cccl component repository (Thrust, CUB)."),
        "cudart": attr.label(mandatory = True, doc = "BUILD file of the cudart component repository."),
        "curand": attr.label(mandatory = True, doc = "BUILD file of the curand component repository."),
        "nvcc": attr.label(mandatory = True, doc = "BUILD file of the nvcc component repository."),
    },
    doc = "Exports HIPIFY_CUDA_PATH (path.bzl): a CUDA toolkit tree for hipify-clang --cuda-path.",
)
