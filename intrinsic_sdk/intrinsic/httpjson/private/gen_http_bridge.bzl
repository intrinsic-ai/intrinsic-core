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

"""Implements gen_http_bridge Bazel rule."""

load("@com_google_protobuf//bazel/common:proto_info.bzl", "ProtoInfo")
load("@io_bazel_rules_go//go:def.bzl", "GoInfo")

_ServiceDescriptorSetsInfo = provider(
    doc = "Transitive FileDescriptorSet files collected from a go_proto_library's proto dependencies.",
    fields = {
        "descriptor_sets": "depset of binary FileDescriptorSet Files.",
    },
)

def _service_descriptor_sets_aspect_impl(target, ctx):
    sets = []
    if ProtoInfo in target:
        sets.append(target[ProtoInfo].transitive_descriptor_sets)
    for attr_name in ("proto", "protos", "embed"):
        val = getattr(ctx.rule.attr, attr_name, None)
        if not val:
            continue
        deps = val if type(val) == "list" else [val]
        for dep in deps:
            if _ServiceDescriptorSetsInfo in dep:
                sets.append(dep[_ServiceDescriptorSetsInfo].descriptor_sets)
    return [_ServiceDescriptorSetsInfo(descriptor_sets = depset(transitive = sets))]

_service_descriptor_sets_aspect = aspect(
    implementation = _service_descriptor_sets_aspect_impl,
    attr_aspects = ["proto", "protos", "embed"],
)

# See bazel/flags/README.md for the policy that governs incompatible change flags.
def _gen_http_bridge_initializer(incompatible_disallow_installed_assets_resolver = None, **_kwargs):
    # Targets that do not set the attribute follow the flag of the same name.
    if incompatible_disallow_installed_assets_resolver == None:
        incompatible_disallow_installed_assets_resolver = select({
            Label("//intrinsic_sdk/bazel/flags:incompatible_disallow_installed_assets_resolver_enabled"): True,
            "//conditions:default": False,
        })
    return {
        "incompatible_disallow_installed_assets_resolver": incompatible_disallow_installed_assets_resolver,
    }

def _gen_http_bridge_impl(ctx):
    output_path = ctx.actions.declare_file(ctx.label.name + "/main.go")

    openapi_file = ctx.file.openapi_path
    service_fds_depset = depset(transitive = [
        go_proto_target[_ServiceDescriptorSetsInfo].descriptor_sets
        for go_proto_target in ctx.attr.services.keys()
    ])

    args = ctx.actions.args()
    args.add("httpjson", "generatemain")
    args.add("--openapi_path", openapi_file.path)
    args.add("--output", output_path)
    args.add(
        "true" if ctx.attr.incompatible_disallow_installed_assets_resolver else "false",
        format = "--incompatible_disallow_installed_assets_resolver=%s",
    )

    direct_inputs = [openapi_file]
    transitive_inputs = [service_fds_depset]
    if ctx.attr.config_proto:
        config_info = ctx.attr.config_proto[ProtoInfo]
        args.add_all(config_info.transitive_descriptor_sets, before_each = "--config_descriptor_set")
        args.add("--config_direct_descriptor_set", config_info.direct_descriptor_set)
        direct_inputs.append(config_info.direct_descriptor_set)
        transitive_inputs.append(config_info.transitive_descriptor_sets)
    if ctx.attr.intrinsic_runtime_field:
        args.add("--intrinsic_runtime_field", ctx.attr.intrinsic_runtime_field)

    args.add_all(service_fds_depset, before_each = "--service_descriptor_set")

    for go_proto_target, grpc_service in ctx.attr.services.items():
        go_info = go_proto_target[GoInfo]
        service_go_importpath = go_info.importpath
        args.add("--http_service", "%s:%s" % (grpc_service, service_go_importpath))

    ctx.actions.run(
        outputs = [output_path],
        inputs = depset(direct = direct_inputs, transitive = transitive_inputs),
        executable = ctx.executable._inbuild,
        arguments = [args],
        mnemonic = "GenHttpBridge",
        progress_message = "Generating HTTP bridge files for %s" % ctx.label.name,
    )

    return [
        DefaultInfo(files = depset([output_path])),
    ]

# gen_http_bridge calls `inbuild httpjson generatemain` for the intrinsic_http_image Bazel macro.
gen_http_bridge = rule(
    implementation = _gen_http_bridge_impl,
    doc = "Generate files name/main.go needed to build an HTTP bridge service asset",
    attrs = {
        "config_proto": attr.label(
            providers = [ProtoInfo],
            doc = "The proto_library declaring the Service Asset's config message. Required when an HTTP-annotated (google.api.http) RPC of a bridged service transitively uses google.protobuf.Any (unless incompatible_disallow_installed_assets_resolver is enabled). Also set to enable runtime resolution of gRPC error details (google.rpc.Status.details) whose types are not in the bridged service protos or their dependencies: this resolves type.intrinsic.ai/ types via ProtoRegistry (already enabled if an HTTP-annotated RPC uses Any), plus types in installed assets' descriptors when incompatible_disallow_installed_assets_resolver is not enabled.",
        ),
        "incompatible_disallow_installed_assets_resolver": attr.bool(
            mandatory = False,
            doc = "If True, does not use InstalledAssetsResolver to resolve google.protobuf.Any messages from the InstalledAssets service. " +
                  "Defaults to the value of the incompatible_disallow_installed_assets_resolver build flag in bazel/flags.",
        ),
        "intrinsic_runtime_field": attr.string(
            mandatory = False,
            default = "",
            doc = "Fully qualified path to a singular ResolvedDependency field in the config message declared in config_proto (e.g., 'pkg.MyConfig.intrinsic_runtime' or 'pkg.MyConfig.http_image_config.intrinsic_runtime'). Set together with config_proto.",
        ),
        "openapi_path": attr.label(
            mandatory = True,
            allow_single_file = True,
            doc = "The path to an OpenAPI file whose content will be inserted into main.go, and which will be returned from the /openapi.yaml endpoint.",
        ),
        "services": attr.label_keyed_string_dict(
            mandatory = True,
            providers = [GoInfo],
            aspects = [_service_descriptor_sets_aspect],
            doc = "A map from go_proto_library targets to their gRPC service FQNs.",
        ),
        "_inbuild": attr.label(
            default = Label("//intrinsic_sdk/intrinsic/tools/inbuild:inbuild"),
            doc = "The inbuild executable.",
            executable = True,
            cfg = "exec",
        ),
    },
    initializer = _gen_http_bridge_initializer,
)
