# Worked Example: Import, Joint Edit, Bundle, and Install

## Path A: Import -> Edit -> Export SDF/GLB

```bash
# Use a unique temp directory per run so parallel agents do not collide.
D="$(mktemp -d)"

inctl scene_object import <input.sdf|input.zip|input.step> \
  --output_file="$D/raw.pbtxt" --name="<object_name>" $CLUSTER_FLAGS

sotk inspect print --input "$D/raw.pbtxt"
sotk inspect poses --input "$D/raw.pbtxt"

sotk edit add_joint \
  --input "$D/raw.pbtxt" --output "$D/edited.pbtxt" \
  --name "<joint_name>" --parent "<parent_link>" --child "<child_link>" \
  --type revolute --origin <x> <y> <z> --axis <ax> <ay> <az> --limits <lower> <upper>

sotk inspect poses --input "$D/edited.pbtxt"

inctl scene_object export \
  --input_file="$D/edited.pbtxt" --format=sdf --output_file="$D/out_sdf.zip" $CLUSTER_FLAGS
```

## Path B: Unpack -> Edit -> Bundle -> Install

```bash
inctl scene_object export \
  --input_file="$D/raw.pbtxt" --format=textproto --output_dir="$D/dir_raw" $CLUSTER_FLAGS

sotk edit add_joint \
  --input "$D/dir_raw" --output "$D/dir_edited" \
  --name "<joint_name>" --parent "<parent_link>" --child "<child_link>" \
  --type revolute --origin <x> <y> <z> --axis <ax> <ay> <az> --limits <lower> <upper>
```

Optionally replace collision meshes before bundling by following
[meshes.md](meshes.md) on `$D/dir_edited`.

Write `$D/manifest.pbtxt`:

```textproto
metadata {
  id {
    package: "ai.intrinsic"
    name: "<name>"
  }
  display_name: "<Display Name>"
  vendor {
    display_name: "<Vendor>"
  }
}
```

Bundle and install:

```bash
inbuild scene_object bundle \
  --input_dir="$D/dir_edited" --manifest="$D/manifest.pbtxt" --output="$D/<name>.bundle.tar"

inctl asset install "$D/<name>.bundle.tar" $CLUSTER_FLAGS
```

## Cleanup

Remove `$D` after copying out any requested output files or installing the bundle:

```bash
rm -rf "$D"
```
