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

"""HIP and SCALE build paths for cuda_library targets.

The CUDA sources stay the single source of truth. With
`--//bazel:gpu_backend=hip`, `hipified_sources` converts a library's sources
and headers with hipify-clang at build time, and `gpu_objects` compiles the
converted sources with ROCm's hipcc; the converted headers are exported under
the same include paths as the CUDA ones, so dependents do not change. With
`--//bazel:gpu_backend=scale`, `gpu_objects` compiles the unmodified CUDA
sources with SCALE's nvcc for AMD GPUs, giving the CUDA reference build that
the HIP port is validated against on the same GPU.
"""

load("@bazel_skylib//rules:common_settings.bzl", "BuildSettingInfo")
load("@rules_cc//cc:action_names.bzl", "CPP_COMPILE_ACTION_NAME")
load("@rules_cc//cc:defs.bzl", "cc_library")
load("@rules_cc//cc:find_cc_toolchain.bzl", "find_cpp_toolchain", "use_cc_toolchain")
load("@rules_cc//cc/common:cc_common.bzl", "cc_common")
load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")

_CUDA_TOOLKIT_INCLUDE_MARKER = "rules_cuda"

def _to_cuda_impl(settings, attr):  # buildifier: disable=unused-variable
    return {"//bazel:gpu_backend": "cuda"}

# hipify-clang parses CUDA, so its dependencies must provide CUDA headers.
_to_cuda = transition(
    implementation = _to_cuda_impl,
    inputs = [],
    outputs = ["//bazel:gpu_backend"],
)

def _join(*parts):
    return "/".join([p for p in parts if p and p != "."])

def _repo_path(ctx, f):
    """Path of a file relative to the root of its repository."""
    p = f.path
    if f.root.path and p.startswith(f.root.path + "/"):
        p = p[len(f.root.path) + 1:]
    ws = ctx.label.workspace_root  # "" for the main repository
    if ws and p.startswith(ws + "/"):
        p = p[len(ws) + 1:]
    return p

def _include_path(ctx, f, strip_prefix, includes):
    """The path a file is included by, which is also its hipified output path.

    With `strip_prefix` (the cuda_library macro's location magic) that is the
    repository path minus the prefix; otherwise it is the path relative to the
    first matching `includes` directory, or to the package.
    """
    p = _repo_path(ctx, f)
    prefix = strip_prefix.lstrip("/")
    if prefix:
        return p[len(prefix) + 1:] if p.startswith(prefix + "/") else p
    pkg = ctx.label.package
    for inc in includes:
        root = _join(pkg, inc)
        if root and p.startswith(root + "/"):
            return p[len(root) + 1:]
    if pkg and p.startswith(pkg + "/"):
        return p[len(pkg) + 1:]
    return p

def _source_include_roots(ctx, strip_prefix, includes):
    """-I roots that make the original (CUDA) headers resolve."""
    ws = ctx.label.workspace_root
    roots = []
    prefix = strip_prefix.lstrip("/")
    if prefix:
        roots.append(_join(ws, prefix))
    for inc in includes:
        roots.append(_join(ws, ctx.label.package, inc) or ".")
    return roots

def _hip_include_root(ctx):
    """The directory the hipified headers are exported from."""
    return _join(ctx.bin_dir.path, ctx.label.workspace_root, ctx.label.package, "_hip")

def _compile_flags(cc_infos, drop_cuda_toolkit):
    """Collects -I/-iquote/-isystem/-D flags from dependencies' CcInfo."""
    flags = []
    headers = []
    for info in cc_infos:
        cc = info.compilation_context
        headers.append(cc.headers)
        for d in cc.defines.to_list():
            flags.append("-D" + d)
        for d in cc.local_defines.to_list():
            flags.append("-D" + d)
        for inc in cc.includes.to_list():
            if drop_cuda_toolkit and _CUDA_TOOLKIT_INCLUDE_MARKER in inc:
                continue
            flags.append("-I" + inc)
        for inc in cc.quote_includes.to_list():
            flags.append("-iquote" + inc)
        for inc in cc.system_includes.to_list():
            if drop_cuda_toolkit and _CUDA_TOOLKIT_INCLUDE_MARKER in inc:
                continue
            flags.extend(["-isystem", inc])

        # `includes` of external repositories (e.g. abseil) are reported here.
        if hasattr(cc, "external_includes"):
            for inc in cc.external_includes.to_list():
                if drop_cuda_toolkit and _CUDA_TOOLKIT_INCLUDE_MARKER in inc:
                    continue
                flags.extend(["-isystem", inc])
    return flags, depset(transitive = headers)

# Host-side toolchain flags that must not be forwarded to hipcc: the target
# triple (hipcc manages host and device targets), prefix canonicalisation, and
# the toolchain's default -std (the HIP action sets its own).
_HOST_ONLY_FLAGS = {"-target": 1, "-no-canonical-prefixes": 0}

def _toolchain_compile_flags(ctx):
    """Compile flags of the C++ toolchain, so hipcc uses the same libc++.

    The repository builds libc++ from source and injects it through the
    toolchain command line (--sysroot=/dev/null -nostdlibinc plus explicit
    header directories). Objects compiled by hipcc must see the same headers
    or they cannot link with the rest of the build.
    """
    cc_toolchain = find_cpp_toolchain(ctx)
    feature_configuration = cc_common.configure_features(
        ctx = ctx,
        cc_toolchain = cc_toolchain,
        requested_features = ctx.features,
        unsupported_features = ctx.disabled_features,
    )
    variables = cc_common.create_compile_variables(
        feature_configuration = feature_configuration,
        cc_toolchain = cc_toolchain,
        user_compile_flags = ctx.fragments.cpp.copts + ctx.fragments.cpp.cxxopts,
        use_pic = True,
    )
    raw = cc_common.get_memory_inefficient_command_line(
        feature_configuration = feature_configuration,
        action_name = CPP_COMPILE_ACTION_NAME,
        variables = variables,
    )
    flags = []
    skip = 0
    for flag in raw:
        if skip:
            skip -= 1
            continue
        if flag in _HOST_ONLY_FLAGS:
            skip = _HOST_ONLY_FLAGS[flag]
            continue
        if flag.startswith("-std="):
            continue
        flags.append(flag)
    return flags, cc_toolchain.all_files

def _implicit_quote_includes(ctx):
    """The repository roots Bazel's own C++ actions add as -iquote directories."""
    flags = ["-iquote.", "-iquote" + ctx.bin_dir.path]
    ws = ctx.label.workspace_root
    if ws:
        flags += ["-iquote" + ws, "-iquote" + _join(ctx.bin_dir.path, ws)]
    return flags

# Where the files of a rules_cuda component go in an installed CUDA toolkit.
_TOOLKIT_LAYOUT = {
    "bin/": "bin/",
    "include/": "include/",
    "lib/": "lib64/",
    "nvvm/": "nvvm/",
}

def _cuda_toolkit_tree_impl(ctx):
    out = ctx.actions.declare_directory(ctx.label.name)
    lines = []
    inputs = []
    for component, target in ctx.attr.components.items():
        marker = "/" + component + "/"
        for f in target[DefaultInfo].files.to_list():
            if marker not in f.path:
                continue
            rel = f.path.split(marker, 1)[1]
            dest = None
            for source, destination in _TOOLKIT_LAYOUT.items():
                if rel.startswith(source):
                    dest = destination + rel[len(source):]
            if rel == "version.json" and component == "cudart":
                dest = rel
            if dest:
                lines.append(f.path + "\t" + dest)
                inputs.append(f)
    manifest = ctx.actions.declare_file(ctx.label.name + ".manifest")
    ctx.actions.write(manifest, "\n".join(lines) + "\n")
    ctx.actions.run_shell(
        inputs = inputs + [manifest],
        outputs = [out],
        command = "while IFS=$'\\t' read -r src dst; do mkdir -p \"$1/${dst%/*}\" && cp -L \"$src\" \"$1/$dst\"; done < \"$2\"",
        arguments = [out.path, manifest.path],
        mnemonic = "CudaToolkitTree",
        progress_message = "Assembling the CUDA toolkit tree for hipify-clang",
    )
    return [DefaultInfo(files = depset([out]))]

cuda_toolkit_tree = rule(
    implementation = _cuda_toolkit_tree_impl,
    attrs = {
        "components": attr.string_keyed_label_dict(
            mandatory = True,
            doc = "rules_cuda component name -> its `*_all_files` target.",
        ),
    },
    doc = """Lays the rules_cuda components out as an installed CUDA toolkit.

hipify-clang's --cuda-path expects one directory with bin, include, lib64 and
nvvm; rules_cuda keeps each redistributable component in its own repository.""",
)

def _hipified_sources_impl(ctx):
    cc_infos = [d[CcInfo] for d in ctx.attr.deps if CcInfo in d]
    dep_flags, dep_headers = _compile_flags(cc_infos, drop_cuda_toolkit = False)
    toolkit = ctx.file._cuda_toolkit
    cuda_path = ctx.attr._cuda_path[BuildSettingInfo].value or toolkit.path
    own_roots = _source_include_roots(ctx, ctx.attr.strip_prefix, ctx.attr.includes)
    outputs = {"srcs": [], "hdrs": []}
    for kind, src in [("srcs", f) for f in ctx.files.srcs] + [("hdrs", f) for f in ctx.files.hdrs]:
        out = ctx.actions.declare_file(
            "_hip/" + _include_path(ctx, src, ctx.attr.strip_prefix, ctx.attr.includes),
        )
        args = ctx.actions.args()
        args.add("--cuda-path=" + cuda_path)
        args.add("-o", out)
        args.add(src)
        args.add("--")
        args.add_all(["-x", "cuda", "--cuda-gpu-arch=sm_70", "-std=c++20"])
        args.add_all(["-I" + r for r in own_roots])
        args.add_all(_implicit_quote_includes(ctx))
        args.add_all(dep_flags)
        ctx.actions.run(
            executable = ctx.executable._hipify,
            arguments = [args],
            inputs = depset(ctx.files.srcs + ctx.files.hdrs + [toolkit], transitive = [dep_headers]),
            outputs = [out],
            mnemonic = "Hipify",
            progress_message = "Hipifying %{output}",
            execution_requirements = {"no-remote": "1"},
        )
        outputs[kind].append(out)
    return [
        DefaultInfo(files = depset(outputs["srcs"] + outputs["hdrs"])),
        OutputGroupInfo(srcs = depset(outputs["srcs"]), hdrs = depset(outputs["hdrs"])),
    ]

hipified_sources = rule(
    implementation = _hipified_sources_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = True),
        "hdrs": attr.label_list(allow_files = True),
        "deps": attr.label_list(providers = [CcInfo], cfg = _to_cuda),
        "strip_prefix": attr.string(default = ""),
        "includes": attr.string_list(),
        "_allowlist_function_transition": attr.label(
            default = "@bazel_tools//tools/allowlists/function_transition_allowlist",
        ),
        "_hipify": attr.label(
            default = "@rocm//:hipify_clang",
            executable = True,
            cfg = "exec",
            allow_single_file = True,
        ),
        "_cuda_path": attr.label(default = "//bazel:hipify_cuda_path"),
        "_cuda_toolkit": attr.label(default = "//bazel:hipify_cuda_toolkit", allow_single_file = True),
    },
    doc = "Converts CUDA sources and headers to HIP with hipify-clang.",
)

def _gpu_objects_impl(ctx):
    cc_infos = [d[CcInfo] for d in ctx.attr.deps if CcInfo in d]
    dep_flags, dep_headers = _compile_flags(cc_infos, drop_cuda_toolkit = True)
    toolchain_flags, toolchain_files = _toolchain_compile_flags(ctx)
    archs = ctx.attr._archs[BuildSettingInfo].value.split(",")
    own_hdrs = ctx.files.hdrs
    if ctx.attr.mode == "hip":
        # Converted headers live under <pkg>/_hip/<include path>.
        roots = [_hip_include_root(ctx)]

        # HIP declares hipError_t [[nodiscard]]; CUDA's cudaError_t is not, and
        # the unmodified sources ignore some return values. Keep that a warning
        # where the toolchain builds with -Werror.
        base_flags = ["-x", "hip", "-Wno-error=unused-value"] + ["--offload-arch=" + a for a in archs]
    else:
        # Original CUDA headers resolve through the source roots.
        roots = _source_include_roots(ctx, ctx.attr.strip_prefix, ctx.attr.includes)

        # SCALE derives the AMD target and its toolkit from the per-target
        # directory it is invoked from; -arch only needs to be a valid NVIDIA
        # value and is otherwise ignored.
        base_flags = ["-x", "cu", "-arch=sm_86"]
    objs = []
    for src in ctx.files.srcs:
        obj = ctx.actions.declare_file(src.basename + ".pic.o")
        args = ctx.actions.args()
        args.add_all(["-c", "-std=c++20"])
        args.add_all(base_flags)
        args.add_all(toolchain_flags)
        args.add_all(["-I" + r for r in roots])
        args.add_all(_implicit_quote_includes(ctx))
        args.add_all(dep_flags)
        args.add_all(ctx.attr.copts)
        args.add(src)
        args.add("-o", obj)

        # SCALE is run through its absolute per-target path on purpose: its
        # driver locates the toolkit relative to that path, which a sandboxed
        # symlink does not provide.
        executable = ctx.executable.compiler if ctx.attr.mode == "hip" else (
            ctx.attr._scale_toolkit[BuildSettingInfo].value + "/bin/nvcc"
        )
        ctx.actions.run(
            executable = executable,
            arguments = [args],
            inputs = depset([src] + own_hdrs, transitive = [dep_headers, toolchain_files]),
            outputs = [obj],
            mnemonic = "HipCompile" if ctx.attr.mode == "hip" else "ScaleCompile",
            progress_message = "Compiling %{output} (" + ctx.attr.mode + ")",
            execution_requirements = {"no-remote": "1"},
        )
        objs.append(obj)
    return [DefaultInfo(files = depset(objs))]

gpu_objects = rule(
    implementation = _gpu_objects_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = True),
        "hdrs": attr.label_list(allow_files = True),
        "deps": attr.label_list(providers = [CcInfo]),
        "copts": attr.string_list(),
        "strip_prefix": attr.string(default = ""),
        "includes": attr.string_list(),
        "mode": attr.string(mandatory = True, values = ["hip", "scale"]),
        "compiler": attr.label(
            executable = True,
            cfg = "exec",
            allow_single_file = True,
        ),
        "_archs": attr.label(default = "//bazel:hip_offload_archs"),
        "_scale_toolkit": attr.label(default = "//bazel:scale_toolkit_path"),
    },
    fragments = ["cpp"],
    toolchains = use_cc_toolchain(),
    doc = "Compiles GPU sources to objects with an external GPU compiler (hipcc or SCALE nvcc).",
)

def hip_library(name, srcs, hdrs, deps, strip_prefix = "", includes = [], copts = [], alwayslink = None, testonly = None, visibility = None):
    """Defines the HIP build of a cuda_library.

    Creates `<name>_hdrs_internal` exporting the hipified headers under the
    same include paths as the CUDA headers, and `<name>` as a cc_library of the
    hipified objects. Both are only compatible with --//bazel:gpu_backend=hip.

    Args:
      name: Target name of the HIP library.
      srcs: CUDA sources.
      hdrs: CUDA headers.
      deps: Dependencies (CUDA headers of dependencies are ignored by hipcc).
      strip_prefix: Include prefix stripped by the enclosing cuda_library macro.
      includes: `includes` of the cuda_library, relative to the package.
      copts: Extra hipcc options.
      alwayslink: Forwarded to the object library.
      testonly: Whether the target is testonly.
      visibility: Target visibility.
    """
    only_hip = select({
        str(Label("//bazel:gpu_backend_hip")): [],
        "//conditions:default": ["@platforms//:incompatible"],
    })
    hip_deps = deps + [Label("//bazel:hip_shims"), Label("@rocm//:hip_headers")]

    hipified_sources(
        name = name + "_hipified",
        srcs = srcs,
        hdrs = hdrs,
        deps = deps,
        strip_prefix = strip_prefix,
        includes = includes,
        testonly = testonly,
        target_compatible_with = only_hip,
        visibility = ["//visibility:private"],
    )
    for group in ["srcs", "hdrs"]:
        native.filegroup(
            name = name + "_hipified_" + group,
            srcs = [":" + name + "_hipified"],
            output_group = group,
            testonly = testonly,
            visibility = ["//visibility:private"],
        )
    cc_library(
        name = name + "_hdrs_internal",
        hdrs = [":" + name + "_hipified_hdrs"],
        strip_include_prefix = "_hip",
        deps = hip_deps,
        testonly = testonly,
        target_compatible_with = only_hip,
        visibility = ["//visibility:private"],
    )
    gpu_objects(
        name = name + "_objs",
        srcs = [":" + name + "_hipified_srcs"],
        hdrs = [":" + name + "_hipified_hdrs"],
        deps = hip_deps + [":" + name + "_hdrs_internal"],
        copts = copts,
        strip_prefix = strip_prefix,
        includes = includes,
        mode = "hip",
        compiler = Label("@rocm//:hipcc"),
        testonly = testonly,
        target_compatible_with = only_hip,
        visibility = ["//visibility:private"],
    )
    cc_library(
        name = name,
        # A header-only library has no objects, and cc_library rejects a srcs
        # label that produces no files.
        srcs = [":" + name + "_objs"] if srcs else [],
        deps = hip_deps + [
            ":" + name + "_hdrs_internal",
            Label("//bazel:hip_managed_pool"),
            Label("@rocm//:amdhip64"),
        ],
        alwayslink = alwayslink,
        testonly = testonly,
        target_compatible_with = only_hip,
        visibility = visibility,
    )

def scale_library(name, srcs, hdrs, hdrs_target, deps, strip_prefix = "", includes = [], copts = [], alwayslink = None, testonly = None, visibility = None):
    """Defines the SCALE build of a cuda_library: unmodified CUDA on AMD.

    Args:
      name: Target name of the SCALE library.
      srcs: CUDA sources, compiled as-is by SCALE's nvcc.
      hdrs: CUDA headers (inputs; exported through `hdrs_target`).
      hdrs_target: The cc_library exporting the original CUDA headers.
      deps: Dependencies (NVIDIA toolkit headers of dependencies are ignored).
      strip_prefix: Include prefix stripped by the enclosing cuda_library macro.
      includes: `includes` of the cuda_library, relative to the package.
      copts: Extra compiler options.
      alwayslink: Forwarded to the object library.
      testonly: Whether the target is testonly.
      visibility: Target visibility.
    """
    only_scale = select({
        str(Label("//bazel:gpu_backend_scale")): [],
        "//conditions:default": ["@platforms//:incompatible"],
    })
    scale_deps = deps + [hdrs_target, Label("//bazel:scale_shims")]
    gpu_objects(
        name = name + "_objs",
        srcs = srcs,
        hdrs = hdrs,
        deps = scale_deps,
        copts = copts,
        strip_prefix = strip_prefix,
        includes = includes,
        mode = "scale",
        testonly = testonly,
        target_compatible_with = only_scale,
        visibility = ["//visibility:private"],
    )
    cc_library(
        name = name,
        # A header-only library has no objects, and cc_library rejects a srcs
        # label that produces no files.
        srcs = [":" + name + "_objs"] if srcs else [],
        deps = scale_deps + [Label("@scale//:redscale")],
        alwayslink = alwayslink,
        testonly = testonly,
        target_compatible_with = only_scale,
        visibility = visibility,
    )
