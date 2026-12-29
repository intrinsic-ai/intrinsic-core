---
name: intrinsic-core-scene-object
description: >-
  Import SDF, mesh, USD, or CAD files into Intrinsic SceneObjects via inctl, inspect
  entity trees and poses, author and modify kinematic joints locally with sotk, process
  collision and visual meshes locally with geotk, and export or bundle SceneObject
  assets. Triggers on scene object import, SDF import, adding joints or kinematics, sotk
  inspect/edit, geotk, mesh simplification, CoACD convex decomposition, or exporting
  SceneObjects to SDF/GLB. Target subsystems: SCENE_OBJECT, KINEMATICS, GEOMETRY, ASSETS.
  Dependencies: inctl, sotk, geotk, inbuild. Anti-keywords: BehaviorTree, ICON faults,
  custom Python skill authoring.
---

# SceneObject Authoring: Tools and Invariants

Choose the minimal sequence of commands needed for the user's request. Check exact
flags with `<tool> <subcommand> --help` before running commands (use `inctl help`,
not bare `inctl --help`).

## Tools

| Tool | Where it runs | Purpose |
| :--- | :--- | :--- |
| `inctl scene_object` | Cluster (`$CLUSTER_FLAGS`) | `import` (CAD/SDF/mesh/USD -> `.pbtxt`) and `export` (`.pbtxt` -> SDF zip, GLB, or unpacked directory) |
| `inctl asset install` | Cluster (`$CLUSTER_FLAGS`) | Install a `.bundle.tar` SceneObject asset into the running solution |
| `sotk inspect` / `sotk edit` | Offline (local) | Print entity tree and root-frame poses; add, update, or delete joints |
| `geotk inspect` / `geotk process` | Offline (local) | Print mesh stats; simplify or convex-decompose meshes |
| `inbuild scene_object bundle` | Offline (local) | Pack an unpacked SceneObject directory + `SceneObjectManifest` into `.bundle.tar` |

Cluster flags (for `inctl` only):
- Local Intrinsic Core: `CLUSTER_FLAGS="--address=localhost:17080"`
- Remote or cloud cluster: `CLUSTER_FLAGS="--org=<org> --cluster=<cluster>"` (or `--address=<host:port>`)

## Non-Obvious Invariants

1. **Two incompatible storage formats — do not mix them:**
   - **Path A (cluster export to SDF/GLB):** `inctl scene_object import` writes a `.pbtxt` referencing cluster CAS (`intcas://...`). Edit it directly with `sotk` and pass it to `inctl scene_object export --format=sdf|glb`.
   - **Path B (offline bundling with `inbuild`):** First unpack via `inctl scene_object export --input_file=<raw.pbtxt> --format=textproto --output_dir=<dir> $CLUSTER_FLAGS` (creates `scene_object.pbtxt` + `geometries/`). Run `sotk` on `<dir>` and `geotk` on `<dir>/geometries`, then pass `<dir>` to `inbuild scene_object bundle --input_dir=<dir> --manifest=<manifest.pbtxt> --output=<out.bundle.tar>`. Do **not** pass `<dir>/scene_object.pbtxt` back to cluster `inctl scene_object export`.
2. **Coordinate frames and units:**
   - `--origin` and `--axis` are in the **root entity frame** (not the parent link frame), as three space-separated numbers (`--origin x y z --axis ax ay az`).
   - Lengths and prismatic limits are in **meters**. Revolute limits are in **radians** at float64 precision (for example `1.5707963267948966` for `90 deg`).
3. **Never hand-edit joint math in `.pbtxt`:** Use `sotk edit` so `parent_t_inboard`, `outboard_t_child`, unit quaternions (tolerance `7e-15`), and `q = 0` link poses stay valid.
4. **Always inspect before editing:** Run `sotk inspect print` and `sotk inspect poses` first; use exact printed entity names rather than guessing.
5. **Input format rules:**
   - Mesh-backed SDFs must be zipped with `model.sdf` and `meshes/` at the zip root.
   - Supported on all clusters: `.sdf`, `.zip` (SDF + `meshes/`), `.glb`, `.gltf`, `.stl`, `.obj`, `.usd*`.
   - STEP/Parasolid (`.step`, `.stp`, `.x_t`, `.x_b`) requires a cluster with CAD import enabled; on Core clusters without CAD import, convert to zipped SDF, `.glb`, or `.usd` first.
6. **Custom `user_data`:** To include custom `user_data` on cluster export, pass `--include_user_data=true --fds_file=<fds.binpb>` to `inctl scene_object export`.
7. **Missing joint coordinates:** Derive coordinates from `sotk inspect poses` and geometry; if interactive, propose a joint table and confirm before editing; if non-interactive, state assumed values explicitly.
8. **Cluster failure limit:** If `inctl` fails with connection refused, `Unavailable`, or `/run/containerd/containerd.sock` errors, retry at most twice, then stop and report the error.
9. **Meshes (`geotk`, Path B only):** `geotk` works on `<dir>/geometries` and never edits `scene_object.pbtxt`, so update the refs there yourself. Only change `Intrinsic_Visual` when asked. Before processing a mesh, read [references/meshes.md](references/meshes.md).

## Done Criteria

Before reporting completion, verify:
- `sotk inspect print` shows the requested `parent -> joint -> child` tree.
- `sotk inspect poses` matches every link's pre-edit `q = 0` root-frame pose.
- If meshes changed, `scene_object.pbtxt` uses the new refs and `geotk inspect` loads each one.
- The requested output command (`inctl scene_object export` for Path A, or `inbuild scene_object bundle` + `inctl asset install` for Path B) exited `0`.

## Known Errors

| Symptom | Cause | Fix |
| :--- | :--- | :--- |
| `UNIMPLEMENTED: CAD scene import is not supported.` | STEP/Parasolid sent to cluster without CAD import | Convert to zipped SDF+meshes, `.glb`, or `.usd` first. |
| `Expected only one root entity` | Multi-link SDF lacks `<joint>` tags | Connect non-root links to the root link with `type="fixed"` joints. |
| `Mesh file doesn't exist` on `.sdf` import | Raw `.sdf` referencing local meshes | Zip `model.sdf` and `meshes/` at zip root and import the `.zip`. |
| Cluster export fails to fetch geometry on `<dir>/scene_object.pbtxt` | Relative `geometries/...` path passed to cluster export | Use CAS-backed `.pbtxt` for cluster export (Path A); use unpacked `<dir>` only for `inbuild` (Path B). |

## Worked Example and Manifest Template

Read [references/end_to_end_example.md](references/end_to_end_example.md) if you need a full command sequence or the `SceneObjectManifest` textproto schema for `inbuild scene_object bundle`.
