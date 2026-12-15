# Intrinsic Core on AMD GPUs: summary of the port

This branch lets Intrinsic Core use an AMD graphics processor (GPU) wherever it
uses an NVIDIA GPU today: the perception GPU kernels, the pose estimator
(FoundationPose and SAM 3, optionally FoundationStereo), the inference
service, and the camera rendering of the Gazebo simulator.

Moving to an AMD GPU takes one build flag:

```
--//bazel:gpu_backend=hip
```

Add it to a build command, and the same targets are built for the AMD GPU:
the kernels, the service images and their manifests. No skill, behavior,
interface or solution has to change.

The port is straightforward, because it stays in the build:

- **No program source of this repository is edited.** Of the 64 files of the
  port, 50 are new. The 14 changed ones are 12 Bazel build files,
  `.gitignore`, and the model file of the Robotiq Hand-E gripper, which
  carries a patch of the machine-tending demo (see "Decisions").
- **The CUDA sources are used as they are.** AMD's hipify-clang converts them
  to HIP, AMD's counterpart of CUDA, when they are built. There is no second
  copy to maintain.
- **Each inference engine has an AMD counterpart behind the same interface.**
  MIGraphX, AMD's inference engine, takes the place of TensorRT for
  FoundationPose and SAM 3. Two patches on the two external libraries of the
  pose estimator add it.
- **Images and manifests have an AMD variant.** The existing asset targets
  select it when the flag is set.
- **A build without the flag is the same as before.** It selects the same
  sources, images and manifests. The one exception is the gripper model,
  which carries the demo's patch in every build of this branch.

The build machine needs ROCm 10.2, AMD's GPU software, and the cluster needs
a Kubernetes device plugin for the AMD GPU; see "Build, deploy and test".

**Every file name in this report is a link.** It opens the history of that
file on this branch: the list of commits that touched it. Click a commit
there to see what it changed. For a file that existed before, the commits of
this branch are the ones at the top.

## Why

Intrinsic Core's GPU workloads are written for NVIDIA's CUDA and TensorRT, so
a computer with an AMD GPU cannot run them on that GPU. With this branch it
can. On the development machine (a Ryzen AI Max+ PRO 395 with its integrated
Radeon 8060S), one vision-guided cycle of the machine-tending demo runs in
simulation with the pose estimation and the camera rendering on the GPU.

The port uses three parts of AMD's GPU software: ROCm 10.2 (the GPU computing
stack), HIP (its programming interface, the counterpart of CUDA) and MIGraphX
(its inference engine, used here directly and through ONNX Runtime).

## What was changed

| Part | NVIDIA build | AMD build (with the flag) | What the port adds |
|---|---|---|---|
| GPU kernels (image processing, HDR fusion) | CUDA, compiled by nvcc | HIP, compiled by hipcc | Build rules only. The existing `cuda_library` macro converts the unchanged CUDA sources with hipify-clang at build time. A pooled allocator for GPU memory is linked into HIP builds. |
| FoundationPose refiner and scorer | TensorRT | MIGraphX, 16-bit floating point | A second inference runner next to the TensorRT one, as a patch on the external library, chosen at build time. |
| FoundationPose renderer and image pipeline | CUDA | HIP | Nothing in the sources; they go through the same build-time conversion as the kernels. |
| SAM 3 | TensorRT | ONNX Runtime with the MIGraphX provider, 16-bit floating point | One engine class with the interface of the TensorRT one, as a patch on the perception pipeline, selected by an environment variable in the image. |
| FoundationStereo (optional) | TensorRT | PyTorch on ROCm | A second build flag, `foundationstereo_pytorch=True`, adds PyTorch and the model code to the image. Without it nothing changes. |
| Pose estimator service | Image on a CUDA and TensorRT base | Image on a Python base plus a ROCm 10.2 layer | An AMD image and manifest. The existing asset target selects them under the flag. The ROCm layer is built from AMD's Python packages with hashed lock files. |
| Gazebo simulator | Base image with Debian bullseye's Mesa | Base image with Debian trixie's Mesa 25 and the ROCm runtime | A second base image and a manifest that requests the AMD GPU, both selected by the flag. |
| Inference service (Triton) | Triton with NVIDIA backends | Triton plus a ROCm 10.2 layer and the MIGraphX provider | Image and asset targets, a model script for ONNX models, test models and a client. |
| Tests | | | Two kernel tests that compare the GPU results with the CPU, and a regression suite. |

## Where to start reading

A few files carry the design. Read them in this order, in seven steps; the
rest follows from them.

1. [`bazel/BUILD`]: the flag `gpu_backend` with its three values, `cuda`,
   `hip` and `scale`, and the settings that every other change selects on. A
   build command that does not name the flag gets `cuda`, so existing
   commands work as before.
2. [`bazel/cc_macros.bzl`]: the existing macro `cuda_library` now builds each
   CUDA library in three variants and hands out the one the flag names.
3. [`bazel/hip.bzl`]: the rules behind the AMD variant. hipify-clang converts
   the unchanged CUDA sources and headers at build time, hipcc compiles them.
4. [`bazel/non_module_deps.bzl`] and [`MODULE.bazel`]: everything the port
   downloads or takes from the build machine, and where from.
5. [`foundation_pose_inference_library_amd.patch`][`intrinsic/production/external/patches/foundation_pose_inference_library_amd.patch`]
   and
   [`foundationpose_perception_pipeline_amd.patch`][`intrinsic/production/external/patches/foundationpose_perception_pipeline_amd.patch`]:
   the MIGraphX runner for FoundationPose and the ONNX Runtime engine for
   SAM 3.
6. [`nvidia_pose_estimator/BUILD`][`intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/BUILD`]:
   how an existing asset target selects an AMD image and manifest. The
   simulator and the inference service follow the same pattern.
7. [`run_regression.sh`][`intrinsic_runtime/amd/tests/run_regression.sh`]:
   what is checked, and against what.

## Look closely at

Most of the port only takes effect when the AMD flag is set. The five points
below deserve the closest reading: the first two are shared with the NVIDIA
build, and the other three decide memory use, numerical accuracy and what the
build downloads.

- **The macro that the NVIDIA build also uses.** Every CUDA library of the
  NVIDIA build goes through `cuda_library` in [`bazel/cc_macros.bzl`]. It
  used to hand a package outside its listed source directories straight to
  the CUDA rule; it now always splits the headers into their own library, and
  marks the CUDA variant as not buildable under `hip` and `scale`.
- **The two patches are applied in every build.** In the FoundationPose
  library the constructor now asks a factory function for its inference
  runner; the NVIDIA build gets the factory from `tensorrt_runner.cu`, where
  it returns the TensorRT runner as before. In the perception pipeline the two
  processors import their engine through a new module that returns the
  TensorRT engine unless `FP_INFERENCE_BACKEND` says otherwise, and the stereo
  processor takes a PyTorch checkpoint instead of the ONNX file when one lies
  in the models directory.
- **The memory pool.** [`bazel/hip_shims/managed_pool.cc`] replaces HIP's two
  calls for managed memory in every program of the AMD build, at link time. It
  keeps freed buffers for reuse, up to 1 GiB; `INTRINSIC_HIP_MANAGED_POOL=0`
  switches it off.
- **16-bit floating point.** The AMD build runs the models with 16-bit
  numbers. Compared with 32-bit numbers on the CPU, the FoundationPose refiner
  differs by 2.7 % against a limit of 3 % in the model test.
- **New downloads.** Each is pinned: the Python packages by lock files with a
  hash for every file, the Debian packages by a lock file, and the MIGraphX
  headers and libraries, the FoundationStereo checkpoint and its model code
  by checksum in [`bazel/non_module_deps.bzl`]. The ROCm compiler and SCALE
  are not downloaded: [`MODULE.bazel`] takes them from `/opt/rocm/core-10.2`
  and `/opt/scale` on the build machine, and only when such a target is
  built.

## Decisions

| Decision | Instead of | Reason |
|---|---|---|
| Convert the CUDA sources at build time | Editing them, or keeping a second copy for HIP | The CUDA sources stay the only version. A first attempt edited them and was reverted the same day; two one-purpose forwarding headers cover what it was for. |
| Pool GPU memory in the build layer | Changing how the kernels allocate | The kernels allocate a new buffer for every intermediate image. With HIP that cost two thirds of an HDR fusion call: 31.3 ms without the pool and 10.8 ms with it, at 1920x1200. |
| 16-bit floating point for FoundationPose | 32-bit | With 32-bit numbers one detection took 30 to 41 s, with 16-bit 12 to 16 s. |
| FoundationStereo from its PyTorch checkpoint | Its ONNX files through MIGraphX | MIGraphX 2.19 does not compile them. |
| SAM 3 box decoder on the CPU | On the GPU like the other three SAM 3 models | A fault in MIGraphX, see "Known limits". |
| Keep a third build, `--//bazel:gpu_backend=scale` | | It compiles the unchanged CUDA sources with the SCALE compiler for the same AMD GPU, which gives the HIP results something to be compared with on one machine. |
| Carry the demo's gripper patch in this branch | Leaving the gripper model as released | The demo applies its patch `robotiq_hande_finger_offset.patch` (5 mm offset of each finger) to the release it pins. A build for the AMD GPU takes a checkout of this branch instead of that release, which bypasses the patch. With the change in the branch, both builds use the same gripper model. |

## How it was checked, and what was not

The regression suite has three tiers (setup in
[`tests/README.md`][`intrinsic_runtime/amd/tests/README.md`]):

| Tier | What it compares | Last result |
|---|---|---|
| `kernels` | The GPU kernels against CPU references: HDR fusion against OpenCV, the image-processing kernels against exact host implementations | Both tests pass, 12 December 2026 |
| `models` | Three models on the GPU with 16-bit numbers against the CPU with 32-bit numbers, on fixed random inputs | 3 of 3 pass, 12 December 2026 |
| `cluster` | On a running cluster: the pods, their GPU requests, a pose estimate against the expected pose, the inference service end to end, one vision-guided cycle of the demo | All pass, 27 November 2026; not repeated since |

On 27 November 2026 the whole suite ran in one go: ten of ten checks passed.

The kernels were also compared with the original CUDA code on the same GPU,
through the SCALE build: in each of the four HDR test cases the HIP build and
the SCALE build differ from OpenCV by the same amounts.

Not checked:

- The NVIDIA build was not tested on this branch, and no result was compared
  with an NVIDIA GPU. No NVIDIA machine was available.
- Everything ran on one machine: Ryzen AI Max+ PRO 395, Radeon 8060S, ROCm
  10.2.0, Ubuntu 24.04.
- No continuous-integration job runs any of this.
- A pose estimate that takes its depth from FoundationStereo. The service
  loads the model and the pipeline's own check of it passes, but the
  simulated camera of the demo supplies depth itself.
- A cycle of the demo with the gripper offset. The cycles and the `cluster`
  tests ran before the gripper model was changed on 15 December 2026.

## Build, deploy and test

Build any target for the AMD GPU by adding the flag:

```
bazel build --//bazel:gpu_backend=hip <targets>
```

Bring up the cluster with the pose estimator and the simulator built for the
AMD GPU (see [`intrinsic_runtime/amd/README.md`](intrinsic_runtime/amd/README.md)):

```
intrinsic_runtime/amd/recover_and_install.sh
```

Run the regression suite (setup in
[`intrinsic_runtime/amd/tests/README.md`](intrinsic_runtime/amd/tests/README.md)):

```
intrinsic_runtime/amd/tests/run_regression.sh kernels models cluster
```

The cluster needs a Kubernetes device plugin that offers the GPU as
`amd.com/gpu`. It is not part of this branch.

The demo that the install script deploys and the `cluster` tests run is the
Open Machine Tending Solution (OMTS, repository `intrinsic-omts`). Its branch
`AMD_acceleration` has its own summary, `amd_port_report.md` at the root of
that repository, and holds the script the `cluster` tests use to run a cycle.

## All changed files

"new" marks a file the branch adds, "changed" one that existed before.

### The build flag and the conversion to HIP

- [`bazel/BUILD`] (changed): the flag `gpu_backend`, its settings, and the
  targets for the forwarding headers and the memory pool.
- [`bazel/cc_macros.bzl`] (changed): `cuda_library` with its three variants.
- [`bazel/hip.bzl`] (new): the rules that convert with hipify-clang and
  compile with hipcc or with SCALE.
- [`bazel/hip_shims/device_types.h`] (new): forwarding header for the one CUDA
  header that hipify-clang does not map.
- [`bazel/hip_shims/managed_pool.cc`] (new): the memory pool.

### ROCm, MIGraphX and the Python packages as dependencies

- [`MODULE.bazel`] (changed): a Python 3.12 toolchain, three sets of Python
  packages, the local repositories `@rocm` and `@scale`, the Debian packages
  for the simulator image.
- [`bazel/non_module_deps.bzl`] (changed): applies the two patches; adds the
  MIGraphX headers and libraries, the FoundationStereo checkpoint and its
  model code.
- [`bazel/rocm/rocm.BUILD`] (new): the ROCm 10.2 installation of the build
  machine as the repository `@rocm`.
- [`bazel/rocm/BUILD`] (new): the image layers with the ROCm Python packages.
- [`bazel/rocm/site_packages.bzl`], [`bazel/rocm/unpack_wheels.py`] (new):
  build such a layer from a set of Python packages.
- [`bazel/rocm/requirements_rocm_10_2.in`],
  [`bazel/rocm/requirements_rocm_10_2.txt`] (new): packages of the inference
  service image (Python 3.12), as written and as locked with hashes.
- [`bazel/rocm/requirements_rocm_10_2_py311.in`],
  [`bazel/rocm/requirements_rocm_10_2_py311.txt`] (new): the same for the
  pose estimator image (Python 3.11).
- [`bazel/rocm/requirements_rocm_10_2_py311_torch.in`],
  [`bazel/rocm/requirements_rocm_10_2_py311_torch.txt`] (new): PyTorch on top
  of that, only used with the FoundationStereo flag.
- [`bazel/migraphx/BUILD`], [`bazel/migraphx/migraphx.BUILD`],
  [`bazel/migraphx/migraphx_headers.BUILD`] (new): MIGraphX's libraries and
  headers as Bazel targets.

### The optional SCALE reference build

- [`bazel/scale/BUILD`], [`bazel/scale/scale.BUILD`] (new): the SCALE
  installation of the build machine as the repository `@scale`.
- [`bazel/scale_shims/channel_descriptor.h`] (new): forwarding header for one
  CUDA header that SCALE does not ship.

### Pose estimator

- [`intrinsic/production/external/patches/foundation_pose_inference_library_amd.patch`]
  (new): the MIGraphX runner next to the TensorRT one, and the factory that
  chooses between them.
- [`intrinsic/production/external/patches/foundationpose_perception_pipeline_amd.patch`]
  (new): the ONNX Runtime engine for SAM 3 and the PyTorch engine for
  FoundationStereo.
- [`intrinsic/production/external/foundation_pose_inference_library.BUILD.bazel`]
  (changed): compiles the MIGraphX runner instead of the TensorRT one in the
  AMD build.
- [`intrinsic/production/external/tao_pytorch_backend.BUILD.bazel`] (new): the
  model code of FoundationStereo.
- [`intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/BUILD`]
  (changed): the AMD image and asset, the FoundationStereo flag, and the
  selection in the existing asset target.
- [`intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/service_manifest_amd.textproto`]
  (new): the service manifest that requests `amd.com/gpu`.

### Gazebo simulator

- [`intrinsic/simulation/docker/BUILD`] (changed): the base image with Mesa 25
  and the ROCm runtime, and the name that selects between the two base
  images.
- [`intrinsic/simulation/gazebo/asset/BUILD`] (changed): uses that name and
  selects the AMD manifest.
- [`intrinsic/simulation/gazebo/asset/gazebo_simulator_manifest_amd.textproto`]
  (new): the simulator manifest that requests `amd.com/gpu`.
- [`bazel/debian_snapshot/trixie_mesa.yaml`],
  [`bazel/debian_snapshot/trixie_mesa.lock.json`] (new): the Debian packages
  of that base image, as written and as locked. The lock file is generated
  and makes up 5,257 of the branch's 11,692 added lines.

### Inference service

- [`intrinsic_inference/assets/inference_service/BUILD`] (changed): the AMD
  image and asset.
- [`intrinsic_inference/assets/inference_service/inference_service_amd.manifest.textproto`]
  (new): the service manifest that requests `amd.com/gpu`.
- [`intrinsic_inference/assets/inference_service/bazel/BUILD`] (changed):
  makes the next two files available to model assets.
- [`intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py`],
  [`intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_config.pbtxt`]
  (new): a model script that serves an ONNX model through the MIGraphX
  provider, and an example configuration for it.
- [`intrinsic_inference/assets/inference_service/testdata/amd/BUILD`] (new):
  two test models, each packaged once for the GPU and once for the CPU.
- [`intrinsic_inference/assets/inference_service/testdata/amd/make_smallnet.py`],
  [`intrinsic_inference/assets/inference_service/testdata/amd/smallnet.onnx`]
  (new): a small generated model and the script that generates it.
- [`intrinsic_inference/assets/inference_service/testdata/amd/smallnet_gpu.pbtxt`],
  [`intrinsic_inference/assets/inference_service/testdata/amd/smallnet_cpu.pbtxt`],
  [`intrinsic_inference/assets/inference_service/testdata/amd/refiner_gpu.pbtxt`],
  [`intrinsic_inference/assets/inference_service/testdata/amd/refiner_cpu.pbtxt`]
  (new): the configurations of the four packaged models.
- [`intrinsic_inference/assets/inference_service/testdata/amd/oip_client.py`]
  (new): a client that sends the same inputs to the GPU and the CPU variant
  and compares the answers.

### Tests

- [`intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/hdr_mertens_test.cc`]
  (new) with its target in
  [`intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/BUILD`] (changed):
  HDR fusion on the GPU against OpenCV on the CPU.
- [`intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/image_proc_test.cc`]
  (new) with its target in
  [`intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/BUILD`]
  (changed): the image-processing kernels against exact host
  implementations.
- [`intrinsic_runtime/amd/tests/run_regression.sh`] (new): the regression
  suite.
- [`intrinsic_runtime/amd/tests/model_parity.py`] (new): the model
  comparisons of the tier `models`.
- [`intrinsic_runtime/amd/tests/README.md`] (new): setup and tiers of the
  suite.
- [`intrinsic_runtime/amd/tests/sam3_reference.py`],
  [`intrinsic_runtime/amd/tests/foundationstereo_torch.py`],
  [`intrinsic_runtime/amd/tests/foundationstereo_tao_loader.py`] (new): tools
  that run the PyTorch models of SAM 3 and FoundationStereo outside the
  service. They are not checks of the suite.

### Gripper model of the demo

- [`intrinsic_control/intrinsic/models/assets/standard_tooling/robotiq_hande/robotiq_hande/robotiq_hande.sdf`]
  (changed): each finger of the Robotiq Hand-E is offset by 5 mm, as the
  demo's patch `robotiq_hande_finger_offset.patch` does on the release it
  pins.

### Scripts for one AMD workstation

- [`intrinsic_runtime/amd/recover_and_install.sh`] (new): brings up Core, the
  demo in simulation built for the AMD GPU, the model assets and the pose
  estimator.
- [`intrinsic_runtime/amd/k3s_disk_thresholds.sh`],
  [`intrinsic_runtime/amd/containerd_lease_gc.sh`] (new): keep a cluster that
  shares one disk with the build from running out of space.
- [`intrinsic_runtime/amd/README.md`] (new): what the scripts are for.

### Housekeeping

- [`.gitignore`] (changed): ignores local planning notes and a local HTML
  rendering of this report.
- [`amd_port_report.md`] (new): this report.

## Known limits

- The SAM 3 box decoder runs on the CPU until
  [ROCm/AMDMIGraphX#5603](https://github.com/ROCm/AMDMIGraphX/issues/5603) is
  fixed. Every other model runs on the GPU.
- FoundationStereo is an option and is off by default.
- The images hold the ROCm packages for one GPU family, `gfx1151`, the one of
  the development machine: the three requirement files and the flag
  `//bazel:hip_offload_archs` name it. Another AMD GPU was not tried.
- The install script registers the workpiece estimator of the machine-tending
  demo with the text prompt "block" and confidence threshold 0.5, because
  "cuboid" at 0.15 does not detect the workpiece in the simulated camera
  image.
- The flag `//bazel:scale_toolkit_path` names a local directory. Only the
  optional SCALE reference build uses it.
- The branch is based on Intrinsic Core release 20261022.0.
- The gripper model is a second copy of what the demo's patch file holds.
  When that patch changes, the model in this branch has to follow, and a demo
  that pins this branch directly has to drop the patch from its
  `MODULE.bazel`.

[`.gitignore`]: /../../commits/AMD_acceleration/.gitignore
[`MODULE.bazel`]: /../../commits/AMD_acceleration/MODULE.bazel
[`amd_port_report.md`]: /../../commits/AMD_acceleration/amd_port_report.md
[`bazel/BUILD`]: /../../commits/AMD_acceleration/bazel/BUILD
[`bazel/cc_macros.bzl`]: /../../commits/AMD_acceleration/bazel/cc_macros.bzl
[`bazel/debian_snapshot/trixie_mesa.lock.json`]: /../../commits/AMD_acceleration/bazel/debian_snapshot/trixie_mesa.lock.json
[`bazel/debian_snapshot/trixie_mesa.yaml`]: /../../commits/AMD_acceleration/bazel/debian_snapshot/trixie_mesa.yaml
[`bazel/hip.bzl`]: /../../commits/AMD_acceleration/bazel/hip.bzl
[`bazel/hip_shims/device_types.h`]: /../../commits/AMD_acceleration/bazel/hip_shims/device_types.h
[`bazel/hip_shims/managed_pool.cc`]: /../../commits/AMD_acceleration/bazel/hip_shims/managed_pool.cc
[`bazel/migraphx/BUILD`]: /../../commits/AMD_acceleration/bazel/migraphx/BUILD
[`bazel/migraphx/migraphx.BUILD`]: /../../commits/AMD_acceleration/bazel/migraphx/migraphx.BUILD
[`bazel/migraphx/migraphx_headers.BUILD`]: /../../commits/AMD_acceleration/bazel/migraphx/migraphx_headers.BUILD
[`bazel/non_module_deps.bzl`]: /../../commits/AMD_acceleration/bazel/non_module_deps.bzl
[`bazel/rocm/BUILD`]: /../../commits/AMD_acceleration/bazel/rocm/BUILD
[`bazel/rocm/requirements_rocm_10_2.in`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2.in
[`bazel/rocm/requirements_rocm_10_2.txt`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2.txt
[`bazel/rocm/requirements_rocm_10_2_py311.in`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2_py311.in
[`bazel/rocm/requirements_rocm_10_2_py311.txt`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2_py311.txt
[`bazel/rocm/requirements_rocm_10_2_py311_torch.in`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2_py311_torch.in
[`bazel/rocm/requirements_rocm_10_2_py311_torch.txt`]: /../../commits/AMD_acceleration/bazel/rocm/requirements_rocm_10_2_py311_torch.txt
[`bazel/rocm/rocm.BUILD`]: /../../commits/AMD_acceleration/bazel/rocm/rocm.BUILD
[`bazel/rocm/site_packages.bzl`]: /../../commits/AMD_acceleration/bazel/rocm/site_packages.bzl
[`bazel/rocm/unpack_wheels.py`]: /../../commits/AMD_acceleration/bazel/rocm/unpack_wheels.py
[`bazel/scale/BUILD`]: /../../commits/AMD_acceleration/bazel/scale/BUILD
[`bazel/scale/scale.BUILD`]: /../../commits/AMD_acceleration/bazel/scale/scale.BUILD
[`bazel/scale_shims/channel_descriptor.h`]: /../../commits/AMD_acceleration/bazel/scale_shims/channel_descriptor.h
[`intrinsic/production/external/foundation_pose_inference_library.BUILD.bazel`]: /../../commits/AMD_acceleration/intrinsic/production/external/foundation_pose_inference_library.BUILD.bazel
[`intrinsic/production/external/patches/foundation_pose_inference_library_amd.patch`]: /../../commits/AMD_acceleration/intrinsic/production/external/patches/foundation_pose_inference_library_amd.patch
[`intrinsic/production/external/patches/foundationpose_perception_pipeline_amd.patch`]: /../../commits/AMD_acceleration/intrinsic/production/external/patches/foundationpose_perception_pipeline_amd.patch
[`intrinsic/production/external/tao_pytorch_backend.BUILD.bazel`]: /../../commits/AMD_acceleration/intrinsic/production/external/tao_pytorch_backend.BUILD.bazel
[`intrinsic/simulation/docker/BUILD`]: /../../commits/AMD_acceleration/intrinsic/simulation/docker/BUILD
[`intrinsic/simulation/gazebo/asset/BUILD`]: /../../commits/AMD_acceleration/intrinsic/simulation/gazebo/asset/BUILD
[`intrinsic/simulation/gazebo/asset/gazebo_simulator_manifest_amd.textproto`]: /../../commits/AMD_acceleration/intrinsic/simulation/gazebo/asset/gazebo_simulator_manifest_amd.textproto
[`intrinsic_control/intrinsic/models/assets/standard_tooling/robotiq_hande/robotiq_hande/robotiq_hande.sdf`]: /../../commits/AMD_acceleration/intrinsic_control/intrinsic/models/assets/standard_tooling/robotiq_hande/robotiq_hande/robotiq_hande.sdf
[`intrinsic_inference/assets/inference_service/BUILD`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/BUILD
[`intrinsic_inference/assets/inference_service/bazel/BUILD`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/bazel/BUILD
[`intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_config.pbtxt`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_config.pbtxt
[`intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py
[`intrinsic_inference/assets/inference_service/inference_service_amd.manifest.textproto`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/inference_service_amd.manifest.textproto
[`intrinsic_inference/assets/inference_service/testdata/amd/BUILD`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/BUILD
[`intrinsic_inference/assets/inference_service/testdata/amd/make_smallnet.py`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/make_smallnet.py
[`intrinsic_inference/assets/inference_service/testdata/amd/oip_client.py`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/oip_client.py
[`intrinsic_inference/assets/inference_service/testdata/amd/refiner_cpu.pbtxt`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/refiner_cpu.pbtxt
[`intrinsic_inference/assets/inference_service/testdata/amd/refiner_gpu.pbtxt`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/refiner_gpu.pbtxt
[`intrinsic_inference/assets/inference_service/testdata/amd/smallnet.onnx`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/smallnet.onnx
[`intrinsic_inference/assets/inference_service/testdata/amd/smallnet_cpu.pbtxt`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/smallnet_cpu.pbtxt
[`intrinsic_inference/assets/inference_service/testdata/amd/smallnet_gpu.pbtxt`]: /../../commits/AMD_acceleration/intrinsic_inference/assets/inference_service/testdata/amd/smallnet_gpu.pbtxt
[`intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/BUILD`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/BUILD
[`intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/hdr_mertens_test.cc`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/gpu/cuda_hdr/hdr_mertens_test.cc
[`intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/BUILD`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/BUILD
[`intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/image_proc_test.cc`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/gpu/cuda_image_proc/image_proc_test.cc
[`intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/BUILD`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/BUILD
[`intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/service_manifest_amd.textproto`]: /../../commits/AMD_acceleration/intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/service_manifest_amd.textproto
[`intrinsic_runtime/amd/README.md`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/README.md
[`intrinsic_runtime/amd/containerd_lease_gc.sh`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/containerd_lease_gc.sh
[`intrinsic_runtime/amd/k3s_disk_thresholds.sh`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/k3s_disk_thresholds.sh
[`intrinsic_runtime/amd/recover_and_install.sh`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/recover_and_install.sh
[`intrinsic_runtime/amd/tests/README.md`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/README.md
[`intrinsic_runtime/amd/tests/foundationstereo_tao_loader.py`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/foundationstereo_tao_loader.py
[`intrinsic_runtime/amd/tests/foundationstereo_torch.py`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/foundationstereo_torch.py
[`intrinsic_runtime/amd/tests/model_parity.py`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/model_parity.py
[`intrinsic_runtime/amd/tests/run_regression.sh`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/run_regression.sh
[`intrinsic_runtime/amd/tests/sam3_reference.py`]: /../../commits/AMD_acceleration/intrinsic_runtime/amd/tests/sam3_reference.py
