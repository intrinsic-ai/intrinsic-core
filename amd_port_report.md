# Intrinsic Core on AMD GPUs: summary of the port

This branch lets Intrinsic Core use an AMD GPU wherever it uses an NVIDIA GPU
today: the perception GPU kernels, the pose estimator (FoundationPose and
SAM 3, optionally FoundationStereo), the inference service, and the camera
rendering of the Gazebo simulator.

The NVIDIA build stays the default and is unchanged. One build flag selects
the AMD build:

```
--//bazel:gpu_backend=hip
```

No CUDA source file, skill, behavior or interface is edited. The port is made
of build rules, AMD variants of images and manifests, two patches on external
libraries, helper scripts and tests: 63 files, 50 of them new.

It uses three parts of AMD's GPU software: ROCm 10.2 (the GPU computing
stack), HIP (its programming interface, the counterpart of CUDA) and MIGraphX
(its inference engine, used here through ONNX Runtime).

## What was changed

| Part | NVIDIA build (default) | AMD build | What the port adds |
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

## Where the changes are

| Path | Contents |
|---|---|
| `bazel/hip.bzl`, `bazel/cc_macros.bzl`, `bazel/BUILD`, `bazel/hip_shims/` | The build flag, the build-time conversion to HIP, the pooled allocator |
| `bazel/rocm/`, `bazel/migraphx/`, `MODULE.bazel`, `bazel/non_module_deps.bzl` | ROCm, MIGraphX and the Python packages as Bazel dependencies |
| `bazel/scale/`, `bazel/scale_shims/` | Optional reference build: `--//bazel:gpu_backend=scale` compiles the unchanged CUDA sources with the SCALE compiler, to compare the HIP results with |
| `intrinsic/production/external/` | The two patches for FoundationPose and the perception pipeline |
| `intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator/` | AMD image, manifest and asset of the pose estimator |
| `intrinsic_perception/intrinsic/perception/gpu/` | The two kernel tests |
| `intrinsic/simulation/`, `bazel/debian_snapshot/` | AMD base image and manifest of the simulator |
| `intrinsic_inference/assets/inference_service/` | AMD image, asset, model script and test models of the inference service |
| `intrinsic_runtime/amd/` | Scripts for a single AMD workstation and the regression suite |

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

## Known limits

- The SAM 3 box decoder runs on the CPU until
  [ROCm/AMDMIGraphX#5603](https://github.com/ROCm/AMDMIGraphX/issues/5603) is
  fixed. Every other model runs on the GPU.
- FoundationStereo is an option and is off by default.
- The install script registers the workpiece estimator of the machine-tending
  demo with the text prompt "block" and confidence threshold 0.5, because
  "cuboid" at 0.15 does not detect the workpiece in the simulated camera
  image.
- The flag `//bazel:scale_toolkit_path` names a local directory. Only the
  optional SCALE reference build uses it.
- The branch is based on Intrinsic Core release 20261022.0.
