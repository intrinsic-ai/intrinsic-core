# Processing Meshes with `geotk`

Works on an unpacked **Path B** directory `<dir>`. Every `geotk process` command takes
`-i "<dir>/geometries" -o "<dir>/geometries" --exact_ref "<ref>"` and prints the refs
it saves. It never edits `scene_object.pbtxt`; step 4 does that.

## Collision meshes

### 1. Inspect

```bash
geotk inspect -i "<dir>/geometries" --exact_ref "<ref>"
```

- Get refs from each link's `Intrinsic_Collision` entries in `scene_object.pbtxt`
  (`geo_ref.exact_geometry_ref`). Process each unique ref once.
- Skip inline primitives (`box`, `cylinder`, `sphere`, `capsule`) unless asked.
- If `bounds (m)` is about 1000x too large, the part was imported in millimeters. Fix
  the import first.

### 2. Simplify dense meshes

Over about 10,000 faces, run `geotk process simplify` first, with
`--max_hausdorff_distance` at 0.5–1% of the largest extent, in meters.

Don't remesh or repair open meshes. CoACD accepts them as they are, and
`geotk process remesh` can drop thin parts, which leaves them without collision geometry.

### 3. Decompose with CoACD

```bash
geotk process coacd -i "<dir>/geometries" -o "<dir>/geometries" \
  --exact_ref "<ref>" --threshold 0.05 --max_convex_hull 8
```

If `sum(hull volumes) / original volume` is above about `1.3`, retry once with
`--threshold 0.02 --max_convex_hull 16`, and keep the result only if the ratio clearly
drops. Open meshes don't report a volume, so skip this check for them.

Don't force a single hull on L-shaped or hollow parts, even small ones like brackets: it
fills in the empty space.

### 4. Update `scene_object.pbtxt`

Within `Intrinsic_Collision`, replace the processed entry with one entry per hull,
keeping any other entries:

```textproto
named_geometries {
  key: "<name>_0"  # Must be unique within the set.
  value {
    geometry { geo_ref { exact_geometry_ref: "<hull_ref_0>" } }
    ref_t_shape { ... }  # Copy from the original entry, if set.
  }
}
```

Don't copy the original `renderable_ref`, which still shows the old mesh. Unreferenced
blobs can stay in `geometries/`, because `inbuild` packs only referenced ones.

## Visual meshes (only when asked)

```bash
geotk process simplify_visual -i "<dir>/geometries" -o "<dir>/geometries" \
  --exact_ref "<ref>" --renderable_ref "<renderable_ref>" --target_triangle_ratio 0.5
```

This keeps textures and materials. The ratio is the fraction of triangles to keep. Omit
`--renderable_ref` if the entry has none. In that `Intrinsic_Visual` entry, replace only
the refs that `geotk` prints.
