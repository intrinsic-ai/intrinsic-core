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

"""Custom rules for composing a World from SceneObject protos, configs, and ObjectWorldUpdates."""

load("//intrinsic_sdk/intrinsic/scene/build_defs:scene_object.bzl", "SceneObjectInfo")

# Characters that would corrupt the tab-separated instances spec or the
# comma-separated --updates_pbtxts flag passed to the compose tool.
_SPEC_FORBIDDEN_CHARS = ["\t", "\n", "\r"]
_UPDATES_FORBIDDEN_CHARS = _SPEC_FORBIDDEN_CHARS + [","]

def _check_no_forbidden_chars(value, forbidden_chars, what):
    for c in forbidden_chars:
        if c in value:
            fail("%s must not contain %r; got: %r" % (what, c, value))

def _is_textproto(file):
    return file.path.endswith(".pbtxt") or file.path.endswith(".textproto")

def _single_textproto_file(target, what):
    files = target.files.to_list()
    if len(files) != 1 or not _is_textproto(files[0]):
        fail("%s must be a single .pbtxt/.textproto file; got: %s" % (what, target.label))
    return files[0]

def _is_scene_object_file(file):
    return file.path.endswith(".gzf") or _is_textproto(file)

def _resolve_scene_object_file(target):
    if SceneObjectInfo in target:
        return target[SceneObjectInfo].gzf
    files = target.files.to_list()
    if len(files) != 1 or not _is_scene_object_file(files[0]):
        fail(
            "Each entry in scene_objects that does not provide SceneObjectInfo " +
            "(e.g. scene_object, sdf_scene_object, usd_scene_object) must be a " +
            "single .gzf, .pbtxt, or .textproto file; got: %s" % target.label,
        )
    return files[0]

def _scene_object_world_impl(ctx):
    if not ctx.attr.testonly:
        fail("scene_object_world is only allowed with testonly = True")

    output_gzf = ctx.actions.declare_file(ctx.label.name + ".gzf")
    instances_spec = ctx.actions.declare_file(ctx.label.name + "__instances.tsv")

    scene_object_files = [
        _resolve_scene_object_file(t)
        for t in ctx.attr.unique_scene_objects
    ]
    config_files = [
        _single_textproto_file(t, "Each config in scene_objects")
        for t in ctx.attr.unique_configs
    ]
    for f in scene_object_files + config_files:
        _check_no_forbidden_chars(f.path, _SPEC_FORBIDDEN_CHARS, "Input file path")
    for f in ctx.files.updates_pbtxts:
        _check_no_forbidden_chars(f.path, _UPDATES_FORBIDDEN_CHARS, "updates_pbtxts file path")

    spec_lines = []
    for idx, instance_name in enumerate(ctx.attr.instance_names):
        so_file = scene_object_files[ctx.attr.scene_object_indices[idx]]
        cfg_idx = ctx.attr.config_indices[idx]
        cfg_path = config_files[cfg_idx].path if cfg_idx >= 0 else ""
        spec_lines.append("%s\t%s\t%s" % (instance_name, so_file.path, cfg_path))

    ctx.actions.write(
        output = instances_spec,
        content = "\n".join(spec_lines) + ("\n" if spec_lines else ""),
    )

    args = ctx.actions.args()
    args.add("--instances_spec", instances_spec.path)
    if ctx.files.updates_pbtxts:
        args.add_joined("--updates_pbtxts", ctx.files.updates_pbtxts, join_with = ",")
    if ctx.attr.skip_kinematic_checks:
        args.add("--skip_kinematic_checks")
    args.add("--output_world_filename", output_gzf.path)

    ctx.actions.run(
        outputs = [output_gzf],
        inputs = [instances_spec] + scene_object_files + config_files + ctx.files.updates_pbtxts,
        executable = ctx.executable._compose_scene_object_world,
        arguments = [args],
        mnemonic = "SceneObjectWorld",
        progress_message = "Composing World %s" % ctx.label.name,
    )

    check_objects_out = ctx.actions.declare_file(ctx.label.name + "_check_objects_out")
    ctx.actions.run_shell(
        inputs = [output_gzf],
        tools = [ctx.attr._check_objects[DefaultInfo].files_to_run],
        outputs = [check_objects_out],
        mnemonic = "CheckObjects",
        command = '"$1" --nocolor --world_gzf_filename "$2" && echo OK > "$3"',
        arguments = [
            ctx.executable._check_objects.path,
            output_gzf.path,
            check_objects_out.path,
        ],
    )

    return [
        DefaultInfo(
            files = depset([output_gzf]),
            runfiles = ctx.runfiles(files = [output_gzf]),
        ),
        OutputGroupInfo(_validation = depset([check_objects_out])),
    ]

_scene_object_world = rule(
    implementation = _scene_object_world_impl,
    attrs = {
        "config_indices": attr.int_list(),
        "instance_names": attr.string_list(),
        "scene_object_indices": attr.int_list(),
        "skip_kinematic_checks": attr.bool(default = False),
        "unique_configs": attr.label_list(allow_files = [".pbtxt", ".textproto"]),
        "unique_scene_objects": attr.label_list(allow_files = True),
        "updates_pbtxts": attr.label_list(allow_files = [".pbtxt", ".textproto"]),
        "_check_objects": attr.label(
            default = Label("//intrinsic/world/tools:check_objects"),
            cfg = "exec",
            executable = True,
        ),
        "_compose_scene_object_world": attr.label(
            default = Label("//intrinsic/world/tools:compose_scene_object_world"),
            cfg = "exec",
            executable = True,
        ),
    },
)

def scene_object_instance(scene_object, config = None):
    """Describes a SceneObject instance with an optional SceneObjectConfig.

    Args:
      scene_object: A SceneObject target (providing SceneObjectInfo, e.g.
        scene_object, sdf_scene_object, usd_scene_object) or a raw SceneObject
        `.gzf`, `.pbtxt`, or `.textproto` file.
      config: Optional `SceneObjectConfig` `.pbtxt` / `.textproto` file.

    Returns:
      A struct value for use in `scene_object_world(scene_objects = ...)`.
    """
    if not scene_object or type(scene_object) not in ("string", "Label"):
        fail("scene_object_instance requires a label string or Label for scene_object; got: %r" % (scene_object,))
    if config != None and (not config or type(config) not in ("string", "Label")):
        fail("scene_object_instance config must be a non-empty label string, Label, or None; got: %r" % (config,))
    return struct(
        _is_scene_object_instance = True,
        scene_object = scene_object,
        config = config,
    )

def scene_object_world(
        name,
        scene_objects = {},
        updates_pbtxts = None,
        skip_kinematic_checks = False,
        compatible_with = [],
        target_compatible_with = [],
        testonly = True,
        visibility = None):
    """Composes a test-only World GZF from SceneObjects, optional SceneObjectConfigs, and ObjectWorldUpdates.

    Args:
      name: Name of the World target to create. The target produces the file
        `<name>.gzf`; an additional alias target `:<name>.gzf` refers to
        `:<name>` so the world can be referenced by either label.
      scene_objects: Dict mapping world object instance name (str) to either a
        SceneObject target/file (providing SceneObjectInfo, e.g. scene_object,
        sdf_scene_object, usd_scene_object, or a raw SceneObject `.gzf`,
        `.pbtxt`, or `.textproto` file) or a `scene_object_instance(
        scene_object = ..., config = ...)` pairing a SceneObject with an
        optional `SceneObjectConfig` `.pbtxt` / `.textproto` file. The same
        target may be instantiated under multiple names.
      updates_pbtxts: Optional list of `ObjectWorldUpdates` `.pbtxt` /
        `.textproto` files applied in order after inserting all scene objects.
      skip_kinematic_checks: If True, skips kinematic sanity checks on robots
        in the composed world.
      compatible_with: List of environments this target is compatible with.
      target_compatible_with: List of target platforms this target is
        compatible with.
      testonly: Must be True; scene_object_world is test-only.
      visibility: Visibility of the build target.
    """
    if not testonly:
        fail("scene_object_world is only allowed with testonly = True")
    if type(scene_objects) != "dict":
        fail("Expected scene_objects to be a dict of {instance_name: target or scene_object_instance(...)}")
    if updates_pbtxts != None and type(updates_pbtxts) != "list":
        fail("Expected updates_pbtxts to be a list")

    unique_scene_objects = []
    so_to_idx = {}
    unique_configs = []
    cfg_to_idx = {}

    instance_names = []
    scene_object_indices = []
    config_indices = []

    for instance_name, entry in scene_objects.items():
        if type(instance_name) != "string" or not instance_name:
            fail("scene_objects keys must be non-empty string instance names; got: %r" % (instance_name,))
        _check_no_forbidden_chars(instance_name, _SPEC_FORBIDDEN_CHARS, "scene_objects instance name")

        if type(entry) in ("string", "Label"):
            so_label = entry
            cfg_label = None
        elif type(entry) == "struct" and getattr(entry, "_is_scene_object_instance", False):
            so_label = entry.scene_object
            cfg_label = entry.config
        else:
            fail(
                "Each value in scene_objects must be a label or scene_object_instance(...); " +
                "got %r for '%s'" % (entry, instance_name),
            )

        so_label = native.package_relative_label(so_label)
        if so_label not in so_to_idx:
            so_to_idx[so_label] = len(unique_scene_objects)
            unique_scene_objects.append(so_label)

        cfg_idx = -1
        if cfg_label != None:
            cfg_label = native.package_relative_label(cfg_label)
            if cfg_label not in cfg_to_idx:
                cfg_to_idx[cfg_label] = len(unique_configs)
                unique_configs.append(cfg_label)
            cfg_idx = cfg_to_idx[cfg_label]

        instance_names.append(instance_name)
        scene_object_indices.append(so_to_idx[so_label])
        config_indices.append(cfg_idx)

    _scene_object_world(
        name = name,
        instance_names = instance_names,
        unique_scene_objects = unique_scene_objects,
        scene_object_indices = scene_object_indices,
        unique_configs = unique_configs,
        config_indices = config_indices,
        updates_pbtxts = updates_pbtxts,
        skip_kinematic_checks = skip_kinematic_checks,
        compatible_with = compatible_with,
        target_compatible_with = target_compatible_with,
        testonly = testonly,
        visibility = visibility,
    )

    native.alias(
        name = name + ".gzf",
        actual = name,
        compatible_with = compatible_with,
        target_compatible_with = target_compatible_with,
        testonly = testonly,
        visibility = visibility,
    )
