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

"""A container layer with the wheels of a pip hub unpacked as site-packages."""

_PYTHON_VERSION_FLAG = "@rules_python//python/config_settings:python_version"

def _python_version_transition_impl(settings, attr):  # buildifier: disable=unused-variable
    return {_PYTHON_VERSION_FLAG: attr.python_version}

# The wheels of a hub are selected by the Python version of the build; the
# image's interpreter decides, not the build's default toolchain.
_python_version_transition = transition(
    implementation = _python_version_transition_impl,
    inputs = [],
    outputs = [_PYTHON_VERSION_FLAG],
)

def _site_packages_layer_impl(ctx):
    wheels = depset(transitive = [w[DefaultInfo].files for w in ctx.attr.wheels]).to_list()
    out = ctx.actions.declare_file(ctx.label.name + ".tar")
    args = ctx.actions.args()
    args.add("--out", out)
    args.add("--prefix", ctx.attr.package_dir.strip("/"))
    args.add_all(wheels)
    ctx.actions.run(
        executable = ctx.executable._unpack,
        arguments = [args],
        inputs = wheels,
        outputs = [out],
        mnemonic = "UnpackWheels",
        progress_message = "Unpacking %d wheels into %%{output}" % len(wheels),
    )
    return [DefaultInfo(files = depset([out]))]

site_packages_layer = rule(
    implementation = _site_packages_layer_impl,
    attrs = {
        "wheels": attr.label_list(
            cfg = _python_version_transition,
            allow_files = [".whl"],
            doc = "`:whl` targets of a pip hub, e.g. its all_whl_requirements.",
        ),
        "package_dir": attr.string(mandatory = True, doc = "Directory in the image, e.g. /opt/amd/site-packages."),
        "python_version": attr.string(mandatory = True, doc = "Python version the wheels are resolved for, e.g. \"3.12\"."),
        "_unpack": attr.label(
            default = "//bazel/rocm:unpack_wheels",
            executable = True,
            cfg = "exec",
        ),
        "_allowlist_function_transition": attr.label(
            default = "@bazel_tools//tools/allowlists/function_transition_allowlist",
        ),
    },
    doc = "Unpacks every wheel into one tar under package_dir, as a container image layer.",
)
