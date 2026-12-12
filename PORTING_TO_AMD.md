# Porting Intrinsic Core to AMD GPUs: Status Report

Date: 2026-11-26. Branch: `AMD_acceleration`, based on Intrinsic Core release
20261022.0 (`50927e35`), the release the OMTS demo pins. Machine: Ryzen AI Max+ PRO 395,
Radeon 8060S (`gfx1151`), Ubuntu 24.04.4, kernel 7.0, ROCm 10.2.0. NPU work is
deferred. A short overview for readers is in
`intrinsic_amd_port_report.md`.

## 1. Goal

Run every workload that uses an NVIDIA GPU in Intrinsic Core on the AMD GPU,
with ROCm 10.2.0 only and CPU placement for small models. Six workstreams:
cluster GPU platform, ML inference service, perception CUDA kernels, pose
estimator (FoundationPose, SAM 3, FoundationStereo), Gazebo rendering, build
and dependency cleanup.

## 1a. Scope rule

Every workload that runs on an NVIDIA GPU today is ported to the AMD GPU.
Nothing is optional, deferred or left on NVIDIA (the NPU is a separate plan by
the user's decision). "CPU" only ever means an additional placement for a
model that already runs on the AMD GPU and measures faster on the CPU. Done
means the OMTS vision-guided cycle runs in simulation with no
`nvidia.com/gpu` request in any pod. Section 2 lists every workstream with
its status.

## 2. Status by workstream

| Workstream | Status | Evidence |
|---|---|---|
| Cluster GPU platform | **Validated on this machine** | k3s v1.36.2 with Istio and the Intrinsic controllers; generic device plugin advertises `amd.com/gpu` x48; two torch pods ran on the iGPU concurrently, 12.3 TFLOPS FP16 each, correct results |
| Perception CUDA kernels | **Ported and validated against the original CUDA on the same GPU** | `--//bazel:gpu_backend=hip` and `=scale`; zero CUDA source changes; HDR fusion and all kernel differential tests pass identically on both backends; HIP within 1.0 to 1.5x of SCALE after the pooled allocator (sections 3.2, 3.3) |
| ML inference service | **Tested on the iGPU** (2026-11-26): upstream Triton 2.71 + ROCm 10.2 wheel layer, reference Python-backend `model.py` on the MIGraphX provider. Standalone and through the Intrinsic service on the cluster: GPU and CPU results agree, restart loads compiled programs from cache, shares the iGPU with the OMTS cycle. Not on the OMTS demo's path | `inference_service_amd_asset`, section 3.6 |
| Pose estimator | **Running in the cluster on the iGPU.** FoundationPose refiner and scorer (MIGraphX, FP16), its renderer and image pipeline (HIP), SAM 3 vision encoder, text encoder and mask decoder (ORT MIGraphX EP, FP16). SAM 3 box decoder on the CPU provider: MIGraphX RoiAlign fault, ROCm/AMDMIGraphX#5603. One detection 12 to 16 s for 3 to 4 candidates (segmentation 0.3 s, against 8.0 s with SAM 3 on the CPU); warm restart about 35 s from the compiled-program cache. FoundationStereo compiles (646 ms per pair) but the demo uses hardware depth | `nvidia_pose_estimator_service_amd_asset`, section 3.5 |
| Gazebo rendering | **Done on the iGPU.** New base image with Debian trixie's Mesa 25.0.7 (`trixie_mesa_with_zenoh`); the stock bullseye Mesa does not know this chip and crashes the render engine. The AMD manifest requires `amd.com/gpu` (limit only), and the platform attaches it; the simulator holds the render node and a vision-guided cycle passes. Installed after the solution deploy by `recover_and_install.sh` | section 3.5 |
| Build and dependency cleanup | Partly done | HIP and SCALE build paths exist behind one flag; two toolkit-path flags still point at local directories; buildifier not yet run |
| OMTS demo | **Vision-guided cycle done** (2026-11-26): unmodified `app_config.yaml`, pose estimator and camera rendering on the iGPU, `Execution successful`, 147 s; detected position within 1 mm of the part's pose in Gazebo. Blind-grid cycle (CPU only) about 133 s. Two deviations in the estimator registration (section 3.5). Open: three-cycle acceptance run, multi-cycle grid loops fail at cycle 2 (part slips in the simulated gripper; OMTS sim-physics item) | recordings in the OMTS fork, `docs/` |

## 3. The perception kernel port

### 3.1 How it works

No file under `intrinsic_perception/` changed except a new test. The port is
entirely in `bazel/`:

- `--//bazel:gpu_backend=hip` makes the existing `cuda_library` macro route to
  `bazel/hip.bzl`. In HIP mode, hipify-clang converts the untouched CUDA
  sources and headers at build time; `hipcc` compiles the result; the
  converted headers are exported under the original include paths, so
  `hdr_utils` and the camera service compile against them unchanged.
- The hipify step analyses its dependencies in CUDA mode through a
  configuration transition, so the parser always sees CUDA headers, never
  hipified ones.
- The `hipcc` action takes its compile flags and input files from the C++
  toolchain through `cc_common`. That is what puts the objects on the
  repository's from-source libc++ and makes them link with everything else.
- ROCm enters as the `@rocm` local repository (`cc_library` headers,
  `cc_import` of `libamdhip64`, tool filegroups). One forwarding header,
  `bazel/hip_shims/device_types.h`, covers the single CUDA header hipify-clang
  does not map.
- In the default configuration nothing changes: the CUDA targets build as
  before and the HIP targets are marked incompatible, so wildcards skip them.

### 3.2 Test results: HIP port versus the original CUDA (via SCALE), same GPU

`cuda_hdr:hdr_mertens_test`, GPU Mertens fusion against the OpenCV CPU
implementation on synthetic three-exposure stacks, Radeon 8060S. The same test
binary built with `--//bazel:gpu_backend=hip` (converted at build time) and
`--//bazel:gpu_backend=scale` (untouched CUDA compiled by SCALE):

| Case | Max abs error, HIP / CUDA (LSB of 255) | Mean abs error, HIP / CUDA | HIP per call (pooled allocator) | HIP without pool | CUDA (SCALE) per call | CPU (OpenCV) |
|---|---|---|---|---|---|---|
| Gray 8-bit 640x480 | 11 / 11 | 0.3138 / 0.3138 | 1.3 ms | 4.4 ms | 1.0 ms | 6.3 ms |
| RGB 8-bit 640x480 | 12 / 12 | 0.0885 / 0.0885 | 2.1 ms | 6.2 ms | 1.9 ms | 8.6 ms |
| RGB 8-bit 17x13 | 3 / 3 | 0.1463 / 0.1463 | 0.40 ms | 1.5 ms | 0.26 ms | 0.13 ms |
| RGB 8-bit 1920x1200 | 10 / 10 | 0.1126 / 0.1126 | 10.8 ms | 31.3 ms | 10.6 ms | 99.4 ms |

**Accuracy: the HIP port is numerically faithful.** Both builds differ from
OpenCV by exactly the same amounts in every case; the residual is the
algorithm (pyramid construction, `powf`/`expf` weights), not the port.
Tolerances stay at max 16, mean 2.0 LSB.

**Performance: identical kernels, different runtime overhead.** A rocprofv3
trace of the HIP build at 1920x1200 shows per fusion call: GPU kernel time
9.4 ms (matching SCALE's whole 10.6 ms), 38 `hipMallocManaged` plus 38
`hipFree` at about 200 and 130 us each (12.7 ms), and about 60 us of extra
overhead on each of the 114 per-kernel `hipStreamSynchronize` calls (7 ms).
Memory copies are 0.3 ms each; the one 171 ms copy in the trace is HIP's lazy
runtime initialisation, excluded by the warm-up. Micro-benchmarks confirm
that copies, bandwidth, and launch latency are at parity between the two
runtimes; SCALE's advantage is a pooled managed allocator and cheaper
synchronisation. `HSA_XNACK`, `HSA_ENABLE_SDMA`, and `HIP_FORCE_DEV_KERNARG`
change nothing.

The original code allocates a fresh managed buffer per intermediate image.
On NVIDIA that is cheap; on HIP it cost two thirds of the call. Fixed in the
HIP build layer only: `bazel/hip_shims/managed_pool.cc` interposes
`hipMallocManaged` and `hipFree` at link time with a size-bucketed pool
(1 GiB cap, pass-through for foreign pointers, `INTRINSIC_HIP_MANAGED_POOL=0`
disables it). With the pool, HIP is within 1.0 to 1.5x of SCALE on every
case, and the per-kernel synchronisation overhead largely disappeared with
it. No CUDA source changed.

### 3.3 Kernel-level results

`cuda_image_proc:image_proc_test` checks `Cast`, `RoundThenCast`, `Clamp`,
`Add`, `Subtract`, `Downsample2x2`, `Upsample2x2`, `SmoothImageWithGaussian5x5`
(both border modes, scale 1 and 4), `PyrDown`, and `PyrUp` against exact host
references of their documented semantics, on sizes 2x2, 17x13, 32x32, 33x31,
and 640x480. Results are identical under HIP and SCALE:

| Kernel | uint8 (gray, RGB) | float32 | HIP at 640x480 (gray / RGB) | SCALE at 640x480 (gray / RGB) |
|---|---|---|---|---|
| Pixelwise (cast, round, clamp, add, subtract) | exact | exact | n/a | n/a |
| Downsample2x2 | exact | exact | 0.015 / 0.052 ms | 0.011 / 0.036 ms |
| Upsample2x2 | exact | exact | 0.046 / 0.130 ms | 0.109 / 0.254 ms |
| Gaussian 5x5 | exact | 1.8e-7 | 0.066 / 0.266 ms | 0.067 / 0.289 ms |
| PyrDown | exact | 1.8e-7 | 0.060 / 0.303 ms | 0.054 / 0.283 ms |
| PyrUp | exact | 1.8e-7 | 0.126 / 0.133 ms | 0.040 / 0.127 ms |

One semantic detail surfaced by the tests: the plain smoothing kernel casts
`sum_weight * sum` to the integer type without clamping, so a scale of four
on a full-range 8-bit image is undefined; the code only uses it on
zero-interleaved upsampled input, and the test exercises exactly that. Both
backends behave identically either way.

### 3.4 SCALE as the CUDA reference

`--//bazel:gpu_backend=scale` compiles the untouched CUDA sources with SCALE
1.7.5's `nvcc` for `gfx1151` and links SCALE's CUDA runtime, exposed as the
`@scale` local repository. One forwarding header (`channel_descriptor.h`,
which SCALE does not ship) is the only accommodation. SCALE's `nvcc` accepts
the toolchain's libc++ flags, so the objects link with the rest of the build.
Two quirks are handled in the rules: SCALE must be invoked through its
per-target directory, from which it derives target and toolkit, and its
runtime is linked by absolute path because it loads its device-code companion
relative to its own location.

### 3.5 Pose estimator and simulator in the OMTS demo (2026-11-26)

What runs where in one vision-guided cycle on the Ryzen AI Max+ PRO 395:

| Step | Runs on | Measured |
|---|---|---|
| Gazebo physics | CPU | |
| Wrist camera rendering | iGPU (Mesa 25 radeonsi) | frame practically identical to the software rendering |
| SAM 3 text-prompt segmentation | iGPU | 0.3 s (8.0 s on the CPU provider) |
| SAM 3 box-prompt refinement | CPU (box decoder) | about 1 s per candidate |
| FoundationPose | iGPU, FP16 | about 1.5 s per candidate and pass, two passes |
| Motion planning, control, executive | CPU | |

Cycle: 147.4 s, host CPU 23 % mean, GPU busy 7 % mean and up to 99 % during
detection. The NPU is not used.

How it is built and deployed:

- OMTS pins Intrinsic Core 20261022.0, and the pose estimator has to be
  built on that release: upstream renamed `IocPoseEstimatorParams` to
  `FoundationPoseEstimatorParams` afterwards, so a newer pose estimator reads
  an estimator saved by the release's train service without its text prompt,
  and OMTS does not build against newer upstream either (packages and proto
  targets moved). This branch is therefore based on that release; until
  2026-11-26 it was based on newer upstream (kept as the local tag
  `amd-acceleration-on-upstream-main-20261126`). OMTS is built with
  `--override_module=intrinsic-core=<this checkout>
  --@intrinsic-core//bazel:gpu_backend=hip`
  (`intrinsic_runtime/amd/recover_and_install.sh`).
- The FoundationPose library's default precision is TF32. The MIGraphX runner
  maps everything except an explicit FP32 to FP16; with FP32 one detection
  took 30 to 41 s.
- Under `gpu_backend=hip` the Gazebo server links the HIP perception kernels,
  so its base image carries the ROCm 10.2 runtime layer
  (`//bazel/rocm:rocm_core_layer`, 1.6 GB) next to Mesa 25.

Deviations from upstream's demo, both in the estimator registration and not
in code: text prompt "block" instead of "cuboid", confidence threshold 0.5
instead of 0.15. On the simulated camera frame SAM 3 scores "cuboid" at 0.10
to 0.14, below the threshold. The original PyTorch SAM 3 checkpoint scores
the same frame at 0.097, so the ONNX export, the ONNX Runtime wrapper and
MIGraphX are faithful; rendering on the iGPU gives the same frame and the
same score. "block" scores 0.67 but matches 16 regions at 0.15, hence the
higher threshold. Why "cuboid" passes in upstream's setup is not explained.

### 3.6 Inference service (Triton) on the iGPU (2026-11-26)

Upstream has no test that runs the inference server with a model (the
`intrinsic-ai/intrinsic-inference` repository tests the service logic against
a mocked Triton), so the test brings its own models and client:
`intrinsic_inference/assets/inference_service/testdata/amd/`. Two ONNX models,
each packaged twice with `intrinsic_mlmodel` and the reference `model.py`, on
the MIGraphX provider (`*_gpu`) and on the CPU provider (`*_cpu`):
`smallnet` (three convolutions, generated) and the FoundationPose refiner at
batch 42. `oip_client.py` sends identical inputs to both variants over the
Open Inference Protocol.

| Check | Result |
|---|---|
| Triton image alone in a pod with `amd.com/gpu` | all four models READY; GPU variants compiled by MIGraphX |
| Same pod without a GPU | GPU variants fail to load (`no ROCm-capable device`), no CPU fallback |
| `smallnet`, GPU against CPU | max abs difference 4e-5 (relative 2.7e-4) |
| Refiner, GPU against CPU (FP16, random inputs) | translation 2.9e-3, rotation 1.6e-2 relative |
| Refiner latency, direct to Triton | GPU 143 ms p50, CPU 841 ms: 5.9x (52 MB of input per request over gRPC) |
| Intrinsic service on the cluster | GPU attached by the platform; the service loads all four model assets |
| Refiner latency through the cluster gateway | GPU 247 ms p50, CPU 929 ms: 3.8x |
| Pod restart | all four loaded 8 s after Triton starts; GPU variants from the program cache (27 s to compile the refiner the first time) |
| Sharing the iGPU with one vision-guided OMTS cycle | cycle succeeds in 149 s, pose estimation 18 s; 564 inference requests, no errors, 296 ms p50; GPU 100 % busy throughout; host memory down to 4 GB available |

What the test changed in the port:

- The AMD manifest requested the GPU as optional and a local cluster would
  have dropped it; it now states the limit only.
- `model.py` read input shapes with the `onnx` package, which the image does
  not have; it now reads them through ONNX Runtime.
- `model.py` cached the compiled program next to the model, which is rewritten
  on every install and lost on a pod restart; it now uses the cache volume
  the manifest mounts (`/models-cache`), keyed by the ONNX file's content.

Upstream behaviour met on the way, not changed here: the service names a
model by its asset id, so a Triton config must not set `name`; installing a
new version of an installed model asset races the old version's unload
against the new load and leaves the model unloaded (intrinsic-core issue #14)
- uninstall first; trace export to `oc-agent` fails on a local cluster and
only produces log noise.

### 3.5a Deployment in one step, and what a cycle really does in Gazebo

**One command.** Under `--//bazel:gpu_backend=hip` the solution's own targets
yield the AMD builds: `nvidia_pose_estimator_service_asset` selects the AMD
image and manifest, the Gazebo asset its Mesa 25 base and manifest. So
`bazel run //:omts_solution -c opt --override_module=intrinsic-core=<this
checkout> --@intrinsic-core//bazel:gpu_backend=hip -- --address=...
--operation_mode=sim` deploys the demo for AMD without touching OMTS.
`recover_and_install.sh` does this, installs the model assets and registers
the workpiece estimator (a solution deploy removes registered estimators,
which the regression suite caught). Verified by the suite's cluster tier.

**Simulation physics.** Logging `/tf` (belief world) and `/tf_sim` (Gazebo)
for the workpiece, the vise jaws and the gripper fingers during a
vision-guided cycle shows why a cycle is only correct in the belief world:

- The vise is not simulated. On "clamp", `schunk_egp_64nnb/jaw_*_joint`
  moves in `/tf` and stays at its open position in `/tf_sim` for the whole
  run.
- The gripper's maximum opening is smaller than the workpiece.
  `raw_stock_2x3x5` is grasped across its 50.8 mm side; the gripper's
  position range ends at 50 mm. Gazebo's log shows the grasp stopping at
  50.17 mm (`actuated_gripper_plugin.cc`), the fixed-joint grasp
  (`fixed_joint_gripper.cc`: "Grasped base_link") and its release at the vise
  ("Detached base_link"), but the opened fingers still pinch the part.
- So the part is picked and carried into the CNC, leaves the vise again with
  the retreating arm, slips out and comes to rest on the table about 0.3 m
  away. The belief world records it in the vise and later back on the infeed
  table; the unload and return move no part, and the Executive reports
  success. A second cycle fails because the camera looks at the believed
  position. The blind-grid mode behaves the same.

This is the OMTS cell's simulation, not the port; it has not been compared
with an NVIDIA machine. Reported upstream as intrinsic-omts #184. Fixing it means a simulated vise and a workpiece
narrower than the gripper's opening (or a wider gripper) in OMTS.

### 3.7 Regression suite (2026-11-26)

`intrinsic_runtime/amd/tests/run_regression.sh [kernels] [models] [cluster]`
re-runs the checks of sections 3.2 to 3.6 and prints `PASS`, `FAIL` or `SKIP`
per check; setup in `intrinsic_runtime/amd/tests/README.md`.

| Tier | Checks | Result 2026-11-26 |
|---|---|---|
| `kernels` | `hdr_mertens_test`, `image_proc_test` with `--//bazel:gpu_backend=hip` | both pass |
| `models` | `model_parity.py`, MIGraphX FP16 against CPU FP32, fixed random inputs | `smallnet` 3.3e-4; FoundationPose refiner 2.7e-2 (limit 3e-2), 41.5 ms against 724 ms; scorer 1.7e-3, 36.9 ms against 537 ms |
| `cluster` | pods; GPU requests; pose estimation against the expected pose; inference service end to end; one vision-guided cycle | all pass: score 0.998 at 0.1 mm; refiner 325 ms against 931 ms through the gateway; cycle 164.6 s |

Full run on 2026-11-27 on a cluster brought up by `recover_and_install.sh`
(with `WITH_INFERENCE_SERVICE=1`, 18 minutes): ten of ten pass, none
skipped. The inference check installs its model assets before starting the
service; installing them while the service starts hit upstream's
load/unload race once.

The model tier's Python environment is created from
`bazel/rocm/requirements_rocm_10_2_py311.txt`; `uv` needs
`--index-strategy unsafe-best-match`, because the lock mixes AMD's indexes
with PyPI. The pose check compares against a recorded pose for the default
OMTS cell after a scene reset. `tests/sam3_reference.py` (original PyTorch
SAM 3 on a saved frame) is a tool, not a suite check: it needs its own
environment. There is no CI for any of this.

## 4. Review of the changes against elegant, minimal, canonical

### 4.1 Repository changes

| Change | Elegant | Minimal | Canonical | Notes |
|---|---|---|---|---|
| `bazel/hip.bzl`: `hipified_sources`, `gpu_objects`, `hip_library`, `scale_library` | yes | yes | yes | Standard rule and macro shape; the transition and `cc_common` are the documented mechanisms for exactly these problems; one object-compile rule serves both external compilers |
| `cuda_library` macro routes by `select` on `//bazel:gpu_backend` | yes | yes | yes | One macro, three backends, incompatible targets skipped by wildcards |
| `@rocm` and `@scale` local repositories in `MODULE.bazel` | yes | yes | yes | How Bazel documents system libraries; non-hermetic by nature. SCALE's runtime is linked by absolute path because it dlopens its device-code companion next to itself |
| `bazel/hip_shims/device_types.h`, `bazel/scale_shims/channel_descriptor.h` | yes | yes | yes | One line of substance each; keep the CUDA tree untouched |
| `bazel/hip_shims/managed_pool.cc` (HIP-only pooled `hipMallocManaged`/`hipFree`) | yes | yes | mostly | Link-time interposition is a standard technique and confined to HIP builds; a runtime-level pool from AMD would be more canonical if one appears |
| `cuda_toolkit_tree` rule in `bazel/hip.bzl` (`//bazel:hipify_cuda_toolkit`) | yes | yes | yes | Lays the rules_cuda components (cccl, cudart, curand, nvcc) out as the toolkit directory hipify-clang parses against, from the `@cuda//:*_all_files` targets, so it does not depend on component repository names. A build action with a sandbox-relative path; `//bazel:hipify_cuda_path` overrides it |
| `//bazel:scale_toolkit_path` string flag | **no** | yes | **no** | Still names a local directory. Deriving it from `@scale` would resolve that repository in every build and fail where SCALE is not installed |
| `cuda_hdr:hdr_mertens_test`, `cuda_image_proc:image_proc_test` | yes | yes | yes | gtest, repo conventions, synthetic inputs, exact references, backend-neutral |
| BUILD and `.bzl` formatting | yes | yes | yes | buildifier 10.2 run on the port's files; the remaining findings are on upstream's own lines in `MODULE.bazel` and four BUILD files, left untouched |

A first attempt edited the CUDA sources to remove dead code and collapse
includes. It was reverted the same day: the port must not touch the sources,
and both problems it solved are handled by the two forwarding headers.

### 4.2 Host and cluster changes

| Change | Elegant | Minimal | Canonical | Notes |
|---|---|---|---|---|
| ROCm 10.2.0 via `amdgpu-install --usecase=rocm --no-dkms` | yes | **no** | yes | `--gfxversion=auto` pulled every GPU target (19 GB); the `gfx1151` metapackages would be a fraction. Cleanup candidate |
| `/opt/rocm` on `/mnt/models` behind a symlink | acceptable | yes | no | Workaround for a nearly full root; harmless to dpkg and documented |
| `/etc/ld.so.conf.d/rocm.conf` | yes | yes | yes | AMD's documented step; the new packaging omits it |
| ONNX Runtime and PyTorch in `uv` venvs from AMD's `whl-next` indexes | yes | yes | yes | AMD's ROCm 10 pip procedure; the per-architecture extras are mandatory |
| k3s via the repo's `setup_k3s.sh` | yes | yes | yes | Same script Intrinsic ships; only the invocation differs |
| kubelet, container images, service volumes bind-mounted to `/mnt/models` | yes | yes | yes | Standard remedy for the kubelet's 10 percent free-space eviction threshold |
| Generic device plugin DaemonSet | yes | yes | mostly | Vendor-neutral; AMD has no sharing-capable plugin for RDNA; the AMD DRA driver remains the long-term target |
| Two-pod sharing test with host-path venv mounts | no | yes | **no** | Throwaway experiment; must not become a pattern |
| SCALE from `pkgs.scale-lang.com` | yes | **no** | yes | Vendor procedure; installs all 30 targets, no single-target package exists; EULA accepted by the user |
| Root execution through `systemd-run` with inline scripts | **no** | yes | no | `systemd-run` expands `${...}` itself and silently broke three steps. Fixed by running scripts from files |

## 5. Canonical procedure distilled from the validated steps

1. **Host.** Ubuntu 24.04 LTS, in-tree `amdgpu`. Keep well over 10 percent
   free on the filesystem holding `/var/lib/kubelet`, `/var/lib/rancher`,
   `/var/lib/file-storage`, and `/opt/rocm`, or bind-mount them to a data
   partition. Add `/etc/ld.so.conf.d/rocm.conf` with `/opt/rocm/core-10.2/lib`. Service
   containers need the `render` and `video` groups or a udev rule.
2. **ROCm 10.2.0** from AMD's apt repository through `amdgpu-install` 31.70,
   `--usecase=rocm --no-dkms`, then `amdrocm-core-dev10.2-gfx1151`.
3. **Python stacks** from `stable.repo.amd.com`: ONNX Runtime 1.29 with
   `onnxruntime-ep-migraphx==1.0.0+rocm10.2.0` and `migraphx==2.19.0+rocm10.2.0`;
   `torch==2.15.0+rocm10.2.0` with `torch[device-gfx1151]` and
   `rocm[libraries,device-gfx1151]`.
4. **Cluster.** `setup_k3s.sh`, then the generic device plugin advertising
   `amd.com/gpu` x48; the renderer maps `nvidia.com/gpu` requests to it.
5. **Kernels.** `bazel build --//bazel:gpu_backend=hip <targets>`; nothing
   else. hipify-clang and hipcc come from `/opt/rocm/core-10.2`, the directory
   the ROCm 10.2 packages install to, through `@rocm`. The built programs
   run on the ROCm 10.2 runtime of the `rocm-sdk-core` Python package: in the
   images through `//bazel/rocm:rocm_core_layer`, in the kernel tests
   through the Python environment of step 3 (`run_regression.sh`).
6. **Validation.** The differential tests against OpenCV, then the SCALE
   configuration of the same tests for the CUDA reference.

## 6. Pitfalls worth remembering

OMTS demo on the iGPU (added 2026-11-26):

- A version mismatch between the pose estimator and the train service does
  not fail; the estimator's text prompt is silently dropped and SAM 3 runs
  with the default prompt "object".
- Comparing the GPU against the CPU provider through the same ONNX files and
  wrapper only proves MIGraphX is faithful. The independent check is the
  original PyTorch checkpoint on the frame the service saw
  (`debug.artifact_dir` in the service config saves it).
- Re-registering an estimator under an existing id does not replace it:
  `inctl asset uninstall` the old one first, and restart the pose estimator
  pod, which caches prompt and threshold per estimator.
- The pose estimator answers `UNAVAILABLE` until its resident warm-up ends;
  the first start compiles the FoundationPose programs (5 to 7 min).
- Packaging the pose estimator holds the image three times (layer, tarball,
  bundle, 15 GB). A build with less headroom than that above the kubelet's
  eviction threshold wipes the cluster.
- A GPU request with `requests: 0` and a limit is "optional" to the asset
  renderer, which keeps it only when the cluster reports a GPU. A local
  cluster hard-codes `HasGpu: false`, so the request is dropped without a
  message; this is why the stock simulator renders in software there. State
  the limit only to make the GPU required.
- `cc_oci_image` does not take a `select` for `base`; route the choice
  through an `alias`.
- A `cuda_library` used from another workspace needs the location prefixes
  of this repository; the macro compares its own repository name, not "main".

Pose estimator port (added 2026-11-25):

- ONNX Runtime 1.29 segfaults at `import onnxruntime` in a distroless image:
  it opens `/etc/machine-id` during module init and calls `fclose` on the
  null `FILE*` when the file is missing (gdb: `fclose+4` from
  `onnxruntime_pybind11_state`). Debian-based images have the file, which is
  why the same wheel imports fine there. Fixed by a one-file layer
  (`//bazel/rocm:machine_id_layer`); worth an upstream ORT report.

- MIGraphX's `migraphx.hpp` has two lines starting with `module ...`; with
  `-std=c++20` clang lexes them as module directives. Fixed by qualifying the
  type in a `patch_cmds` on the headers archive; worth an upstream PR.
- `migraphx/api/export.h` and `migraphx/config.h` are CMake-generated; the
  Bazel headers target generates both (export macro, `MIGRAPHX_ENABLE_ONNX`,
  `MIGRAPHX_ENABLE_TENSORFLOW`).
- `program.run_async(params, stream)` takes the stream handle itself, not a
  pointer to it; MIGraphX matches the type name `ihipStream_t`.
- ONNX Runtime's EP-context cache (`ep.context_enable`) refuses graphs with
  free dimensions; pin them with `add_free_dimension_override_by_name` from
  the ONNX input metadata first.
- ONNX Runtime falls back to the CPU provider silently when a plugin EP
  option is wrong or the EP is attached through `providers=`; always check
  `get_providers()` after creating the session.
- MIGraphX 2.19 cannot compile the dynamic FoundationStereo export even with
  fixed input dims; simplify it statically first, and keep large tensors
  unfolded (`tensor_size_threshold`) or the ONNX file exceeds 2 GB.
- The commercial FoundationStereo ONNX files (`nvidia/c-foundationstereo-s`)
  do not compile in MIGraphX 2.19 at all: `simplify_reshapes` fails, with the
  pass disabled MLIR rejects a `tensor.collapse_shape`, and the statically
  simplified 416x640 graph was OOM-killed at 23 GB after 42 minutes. Use the
  PyTorch checkpoint instead (next steps, item 2).
- PyTorch on ROCm: the first inference at a new input size lets MIOpen pick
  convolution algorithms and peaks at 14-16 GB (FP16) or 28 GB (FP32) of GPU
  memory; later runs read MIOpen's user database and peak at 1.5 GB. The
  pose estimator image keeps it on the models volume
  (`MIOPEN_USER_DB_PATH=/models/miopen`).
- `torch.compile` fails under `torch.inference_mode` on the TAO
  FoundationStereo code (guard on a NumPy value); use `torch.no_grad`.
- Do not edit `recover_and_install.sh` while it runs: bash reads a script
  as it executes it and the run ends with a syntax error.
- `pkg_tar(strip_prefix = ".")` keeps the `external/<repo>/` prefix for
  files of an external repository; use `pkg_files` with
  `strip_prefix.from_pkg()`.
- `pkill -f <pattern>` matches the shell that runs it when the pattern is in
  the command line.



- ROCm 10 wheels are kpack-split: without the per-architecture device
  packages every kernel launch fails with `hipErrorInvalidKernelFile`.
- The ROCm execution provider is gone from ONNX Runtime since 1.23; MIGraphX
  is the only GPU provider and it is an out-of-tree plugin.
- AMD's ROCm 10.2 packages install to `/opt/rocm/core-10.2`, not to
  `/opt/rocm` itself, and ship `hipify-clang` in the core set; MIGraphX is
  pip-only.
- Objects compiled by an external compiler must use the repository's
  from-source libc++, obtained from the toolchain via `cc_common`, or they do
  not link.
- hipify-clang must parse against CUDA headers of dependencies, hence the
  configuration transition; it also chokes on Bazel's clang-21
  `cuda_wrappers` include, which the rule filters.
- HIP reports 20 multiprocessors on the 8060S, meaning WGPs, not 40 CUs.
- MIGraphX compiles slowly even for tiny graphs; the compiled-model cache is
  not optional. FP32 is five times slower than FP16 on this GPU.

## 7. Next steps

1. OMTS simulation: a simulated vise and a workpiece the gripper can release
   (section 3.5a); until then multi-cycle runs cannot pass in either mode.
2. FoundationStereo inside the pose estimator service: done as an option.
   The ONNX route is closed for the commercial model (see pitfalls), so the
   model runs from NVIDIA's PyTorch checkpoint
   `trainable_foundation_stereo_small.pth` with the model code of
   `NVIDIA/tao_pytorch_backend` (`foundation_stereo`, `encoder: vits`) and
   `torch==2.15.0+rocm10.2.0`.
   - Build flag
     `--//intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator:foundationstereo_pytorch=True`
     (with `--//bazel:gpu_backend=hip`): adds PyTorch ROCm
     (`//bazel/rocm:rocm_torch_site_packages_layer_py311`, 2.9 GB) and the TAO
     model code (`@tao_pytorch_backend`, under `/opt/amd/tao`) to the AMD
     image and makes the default config name the data asset
     `foundationstereo_pytorch_models`
     (`:foundationstereo_pytorch_model_data_asset`). Without the flag nothing
     changes.
   - Pipeline patch: `inference/stereo/torch_engine.py`
     (`TorchStereoEngine`); `ModelPaths.preferred` returns the checkpoint
     when it is in the models directory and `FoundationStereoTrtProcessor`
     then uses the PyTorch engine. No change to the service code.
     `FP_STEREO_TORCH_PRECISION` (fp16), `FP_STEREO_TORCH_ITERS` (22),
     `FP_STEREO_TORCH_COMPILE` (off).
   - `WITH_FOUNDATIONSTEREO_PYTORCH=1 intrinsic_runtime/amd/recover_and_install.sh`
     deploys it. The default `sensor_routing.depth_source` stays
     `DEPTH_SOURCE_HARDWARE`; with `DEPTH_SOURCE_AUTO` or
     `DEPTH_SOURCE_STEREO` the service loads the model.
   - Verified on the cluster: the pipeline's
     `tools/verify_foundationstereo.py` passes in the image (error 0.00 px
     at 640x416), the service's FoundationStereo warmup succeeds (10.3 s)
     with `DEPTH_SOURCE_AUTO`, and the regression suite passes with the
     model resident. Not exercised: a pose estimate that takes its depth
     from stereo, because the simulated camera of the demo supplies hardware
     depth.
   - Standalone timings (320x736, 22 iterations, disparity error 0.003 px):
     FP32 2.87 s, FP16 autocast 0.97 s, FP16 + `torch.compile` 0.83 s (235 s
     compile on first start), convolution search (`cudnn.benchmark`) no
     gain, 8 iterations 0.75 s; reproduce with
     `intrinsic_runtime/amd/tests/foundationstereo_torch.py`.
3. Move the SAM 3 box decoder to the iGPU once ROCm/AMDMIGraphX#5603 is
   fixed.
4. An NVIDIA reference run of the same view would settle the "cuboid"
   prompt; not available.
5. Benchmark mode with device-event timing; the SCALE path flag.
