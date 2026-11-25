# Intrinsic Core on AMD: Migrating Every NVIDIA GPU Workload to the AMD GPU

Date: 2026-11-25 (rewritten; full-migration scope)

Repository: https://github.com/intrinsic-ai/intrinsic-core

Branch: `AMD_acceleration`

> Status: Plan based on a complete inventory of NVIDIA GPU dependencies in the
> repo at commit `3b8cf60a`, a line-by-line audit of the affected code, and
> the AMD software status as of November 2026. Hardware facts were read from
> the development machine. Nothing has been built or deployed yet.
>
> Goal: **everything that runs on an NVIDIA GPU today runs on the AMD GPU
> after this plan**, with small models placed on the CPU where that is
> faster. Target hardware is the Radeon 8060S iGPU (`gfx1151`) in the Ryzen
> AI Max+ PRO 395; the design keeps other RDNA 3 and RDNA 4 parts in reach.
> The XDNA 2 NPU remains deferred to
> `intrinsic_inference_amd_npu_deferred_plan.md`.

## Scope rule (binding for every section below)

**Every workload that runs on an NVIDIA GPU today is ported to run on the AMD
GPU. No exceptions, no "optional", no "stretch goal", no "stays on NVIDIA",
no "CPU instead".** Concretely:

| Workload | NVIDIA today | Must run on the AMD GPU | Port status (2026-11-25) |
|---|---|---|---|
| Perception GPU kernels (HDR fusion, pyramids, resize, pixelwise) | CUDA via `rules_cuda` | HIP via hipify-clang at build time | **Done**, bit-identical to CUDA on the same GPU (3.4) |
| ML inference service backend | NVIDIA Triton image | Triton with a ROCm 10.2 Python layer; ONNX models as Python-backend models on the MIGraphX provider | Redone after the 7.2 image was rejected; wheel lock and image layer in progress (2.5) |
| Pose estimator: FoundationPose refiner and scorer | TensorRT engines | MIGraphX programs | **Done**: compile, run and match CPU FP32 on the 8060S; `register()` 1.17 s warm, `track()` 4 ms (4.6) |
| Pose estimator: SAM 3 (4 models) and FoundationStereo | TensorRT engines via `tensorrt_bindings` | ONNX Runtime MIGraphX plugin EP | Engine done (`OrtEngine`, validated on the refiner); FoundationStereo needs the static re-export (4.6); SAM 3 waits for the user's export |
| Pose estimator: CUDA rasterizer and pipeline kernels, host CUDA runtime code | `builtin_raster_renderer.cu`, `cuda_pipeline.cu`, three `.cpp` | HIP via hipify-clang (audited: 0 unconverted refs) | **Done**: builds and runs, zero source edits (4.6) |
| Pose estimator: TensorRT runner | `tensorrt_runner.cu` (TensorRT C++ API) | New `migraphx_runner` behind the existing `IInferenceRunner` | **Done** (4.6) |
| Pose estimator image and manifest | `nvcr.io/nvidia/tensorrt`, `nvidia.com/gpu` | ROCm 10.2 image, `amd.com/gpu` | Not started; next step |
| Gazebo camera rendering | NVIDIA GL from the container toolkit | Mesa `radeonsi` on the render node | Not started (5) |
| Cluster GPU platform | NVIDIA device plugin, `nvidia.com/gpu` | generic device plugin now, AMD DRA driver later, `amd.com/gpu` | Done on this machine (1.2) |
| NPU | n/a | n/a | Out of scope by the user's decision; separate plan |

The words "CPU" and "CPU placement" in this plan mean one thing only: a model
that already runs on the AMD GPU may additionally be placed on the CPU when
measurement shows it is faster there (2.4). CPU is never the substitute for
a port. The plan is finished when the OMTS vision-guided cycle (7.2, M3)
runs in simulation with **zero NVIDIA dependencies in any pod**, i.e.
`kubectl get pods -A -o yaml | grep -c nvidia.com/gpu` is 0 and every GPU
stage shows activity in `amd-smi`.

## Remaining steps, in order (status 2026-11-25 evening)

| # | Step | Owner | Status |
|---|---|---|---|
| 1 | Inference service: hashed lock of the ROCm 10.2 wheels (Python 3.12) from AMD's three indexes | agent | **done**: `bazel/rocm/requirements_rocm_10_2.txt` |
| 2 | Inference service: Bazel pip hub for that lock, wheel layer on the Triton base image, `inference_service_amd_asset` builds | agent | hub and 7.5 GB layer **done** (`//bazel/rocm:rocm_site_packages_layer`), image wired; asset build pending |
| 3 | Inference service: reference Python-backend `model.py` that runs an ONNX model on the MIGraphX provider; one model asset round trip through the proxy on the cluster | agent | `model.py` **done** (`inference_service/bazel/onnxruntime_migraphx_model.py`); cluster round trip pending |
| 4 | Pose estimator: static FoundationStereo compile | agent | **done** with `MIGRAPHX_DISABLE_PASSES=simplify_reshapes`: 34 min compile once, 646 ms per pair, max 0.29 px disparity error (4.6). Follow-up: file the pass failure upstream, shrink the 2 GB program |
| 5 | Pose estimator: AMD image (ROCm 10.2 wheel layer plus `libfoundation_pose_nvidia.so` built with `--//bazel:gpu_backend=hip`), manifest with `amd.com/gpu`, `FP_INFERENCE_BACKEND=onnxruntime-migraphx` | agent | image, manifest and asset built and installed; instance scheduled on `amd.com/gpu` and warms FoundationPose on the GPU in 1.3 s; first run crashed at SAM 3 warmup on `import onnxruntime` (distroless lacks `/etc/machine-id`, ORT 1.29 fcloses NULL); fixed with `//bazel/rocm:machine_id_layer`, redeploy running |
| 6 | Pose estimator: SAM 3 ONNX export (`prepare_sam3_models.sh`, SAM licence on Hugging Face) | **user** | **done**: `/mnt/models/opt/sam3_models` |
| 7 | Pose estimator: SAM 3 on the ORT engine, end-to-end `PoseEstimationService` call in `sim` | agent | gate: vision, text and mask decoder run on the MIGraphX EP (4.6); box decoder blocked by two MIGraphX defects, FP32 retry running |
| 8 | Demo M1: download `intrinsic-base-linux-amd64.tar` and `inctl` of release 20261022.0 (commands in 7.2) | **user** | **done** |
| 9 | Demo M1: deploy Intrinsic Core, deploy OMTS in `sim`, grid-mode patch, one cycle | agent | **done 2026-11-25 19:10**: OMTS deployed in `sim` from the pinned worktree; grid mode wired in OMTS (`AMD_acceleration` branch of `~/GitHub/intrinsic-omts`, commit `5f7177f`: `main.py`, `pick.py`, `vision.py`, `dynamic_frame_calculator.py`, `app_config_grid.yaml`); one full cycle pick, load, machining, unload, place back: `Execution successful`, 2 min 11 s. Pose estimator pod stays Pending as expected |
| 10 | Demo M2: capture script and CPU-only baseline run | agent | **done**: frozen baseline after the cluster recovery = `/mnt/models/opt/runs/` single-cycle run, success, 132.7 s wall, host CPU mean 5.3 % / p95 9.6 %, GPU busy 0 % (grid mode uses none). Earlier single-cycle runs: 130.6, 163.3, 126.9 s. Multi-cycle grid loops fail at cycle 2 (part displaced in Gazebo; OMTS sim-physics item) |
| 11 | Gazebo camera rendering on `radeonsi` in the OMTS deployment | agent | manifest done: the gzserver image already ships Mesa with `radeonsi_dri.so`, `libdrm_amdgpu`, `libgbm`, `libEGL_mesa`, `libGLX_mesa`; `gazebo_simulator_manifest_amd.textproto` requests `amd.com/gpu` and is selected by `--//bazel:gpu_backend=hip`. The deployed sim today has no GPU device at all (pod resources `{}`), i.e. renders in software. Verification (renderer string, camera image) needs the M3 redeploy |
| 12 | Demo M3: vision-guided OMTS cycle on the AMD GPU, before-and-after table | agent | after 5, 7, 11 |
| 12a | **Disk budget on this machine (binding).** k3s, Bazel output bases and all images share the 425 GB `/mnt/models`. Four disk-pressure evictions on 2026-11-25 wiped the cluster. **Root cause found:** every asset install, solution deploy and Core deployer run ingests image blobs into containerd under leases with a 4 h expiry; repeated installs pinned 41 GB of unreferenced content that `crictl rmi --prune` cannot free. Fix: `/mnt/models/opt/scripts/ctr_lease_gc.sh` (removes the `gc.expire` leases; containerd GC reclaimed 41 GB in seconds), run after every install. Second lever: the pose estimator's ROCm layer no longer carries torch (4.6 GB instead of 7.5 GB; the service never used torch). Recovery after an eviction is scripted: `/mnt/models/opt/scripts/recover_and_install.sh`. Still valid: kubelet thresholds at 5 % (`/etc/rancher/k3s/config.yaml`); delete image tars after installing; `bazel run //:omts_solution` re-installs the NVIDIA pose estimator asset, so the AMD asset is installed afterwards and the instance recreated | agent | in force |
| 13 | Kernel workstream leftovers: device-event benchmark mode, repository rules for the toolkit paths, buildifier | agent | any time |

## Executive summary

Six things in Intrinsic Core use an NVIDIA GPU. They need different
treatments and share one platform layer:

| # | Component | NVIDIA dependency today | AMD replacement | Nature of the work |
|---|---|---|---|---|
| P | **Cluster GPU platform** (`setup_nvidia.sh`, k3s containerd runtime, NVIDIA device plugin with 48-way time slicing, `nvidia.com/gpu` in four manifests, `renderutil.go` allowlist) | Driver, container toolkit, device plugin, resource name | `amdgpu` in-tree driver, ROCm device plugin or HAMi AMD plugin for sharing, `amd.com/gpu`, renderer mapping of the resource name | New setup script, renderer change, sharing strategy |
| 1 | **ML inference service** (`intrinsic_inference/`) | Stock NVIDIA Triton container | Triton with a ROCm 10.2 Python layer (ONNX Runtime 1.29 + MIGraphX plugin EP, MIGraphX 2.19, PyTorch 2.15 ROCm) in a sibling asset; models are Python-backend models that select the MIGraphX provider | One image layer and one reference model.py; proxy, lifecycle, protos, assets unchanged |
| 2 | **Perception GPU kernels** (`intrinsic_perception/.../gpu/`, used by software HDR in the camera service) | 2,300 lines of CUDA C++ built with `rules_cuda` | hipify-clang to HIP; `hip_library` Bazel path | Mechanical port; Bazel is the hard part |
| 3 | **Pose estimator** (`nvidia_pose_estimator`: FoundationPose, SAM 3, FoundationStereo) | TensorRT 10 engines, `tensorrt_bindings`, `cuda.bindings`, CUDA renderer library, `nvcr.io/nvidia/tensorrt` base image | MIGraphX (or ONNX Runtime + MIGraphX EP) for the seven ONNX models, hipified renderer and pipeline kernels, ROCm base image | Largest workstream; the TensorRT runner is a rewrite |
| 4 | **Gazebo simulator** (`gazebo_simulator_manifest.textproto`) | GPU rendering of simulated cameras through NVIDIA GL injected by the container toolkit | Mesa `radeonsi` already in the image, render node from `/dev/dri` | Configuration and verification, little code |
| 5 | **Build and dependency hygiene** (`.bazelrc`, `MODULE.bazel`, `requirements.in`, `nvidia_libs`, `nvidia_opengl`) | CUDA toolchain flags, CUDA wheels, GPU base images, TensorFlow CUDA libs | HIP toolchain flags, ROCm wheels, ROCm images; unused NVIDIA declarations removed or left dormant | Cleanup |

Items 1 and 2 reuse the design and analysis of the earlier plan revisions.
Items P, 3, 4, and 5 are new in this revision.

## 0. Hardware and software baseline

### 0.1 ROCm version policy

**All work targets ROCm 10.2.0, the latest release, and nothing older.** This
is a hard requirement, not a preference:

- 10.2.0 is the first release whose official support matrix lists both
  `gfx1151` (Strix Halo) and `gfx1150` (Strix Point) for ROCm, PyTorch 2.15,
  ONNX Runtime, and MIGraphX 2.19. Earlier releases needed TheRock nightlies,
  `HSA_OVERRIDE_GFX_VERSION` hacks, or gfx1100 kernels running on gfx1151.
- The MIGraphX execution provider ships as an ONNX Runtime plugin only from
  ROCm 10 onward; the in-tree ROCm EP that older guides use was removed in
  ONNX Runtime 1.23.
- `hipify-clang` from 10.2.0 supports CUDA 7.0 through 13.2, which covers the
  CUDA 12.8.1 toolkit the repo already fetches.

**The rule applies to every container image, not only the host.** An image
may contain ROCm 10.2.0 user space or none at all. Any prebuilt image whose
ROCm user space is another release is rejected, whatever it would save:
this includes AMD's Triton fork image (`rocm/tritoninferenceserver:...rocm7.2...`),
`rocm/pytorch` tags other than 10.2, and TheRock nightlies. Before an image
is adopted, verify inside it: `ls /opt/rocm*` shows only 10.2 (or nothing),
`python -c "import torch; print(torch.version.hip)"` starts with `7.1`
(the HIP runtime of ROCm 10.2 is 7.1x), `amd-smi version` reports 10.2.
Decision log: 2026-11-25, the 7.2 Triton image was proposed as a shortcut
and rejected by the user; the inference service path in 2.2 was redone.

Consequences: the host installs ROCm 10.2.0 from `repo.radeon.com`; every
container image (`rocm/dev-ubuntu-24.04:10.2`, `rocm/pytorch` with the 10.2
tag) and every wheel (`torch` 2.15 ROCm 10.2, `onnxruntime` 1.29 with
`onnxruntime-ep-migraphx` built for ROCm 10.2, `migraphx-libs` 10.2) is
pinned to the same release; the hermetic ROCm tarball used by Bazel for
`hip_library` and hipify-clang is the 10.2.0 tarball; TheRock nightlies are
not used. When AMD ships a newer release, the whole set moves together after
re-running the Phase 1 benchmarks. References to ROCm 7.x in this document
describe third-party status reports or AMD's Triton fork, not targets.

Read from the development machine on 2026-11-24:

| Item | Value | Consequence |
|---|---|---|
| APU | AMD Ryzen AI Max+ PRO 395 (Strix Halo), 16 cores / 32 threads | Officially supported by ROCm 10.2 |
| iGPU | Radeon 8060S, PCI `1002:1586`, LLVM target `gfx1151`, RDNA 3.5, 40 CUs, wave32 default | `--offload-arch=gfx1151`; PyTorch 2.15 ROCm wheels and MIGraphX 2.19 list it |
| Kernel | `7.0.0-43-generic`, `amdgpu` loaded, `/dev/kfd` and `/dev/dri` present | ROCm user space is all that is missing on the host |
| RAM | 32 GB unified, shared between CPU and GPU; BIOS UMA carve-out decides the split | The pose estimator alone wants 16 to 24 GB of GPU memory on NVIDIA; see 4.3 |
| ROCm | **ROCm 10.2.0 installed 2026-11-25** via `amdgpu-install` 31.70 (`--usecase=rocm --gfxversion=auto --no-dkms`), 246 `amdrocm*10.2` packages at `10.2.0-2` from `repo.radeon.com/rocmradeon/apt/26.17`. The broken 7.2.1 set was purged first. HIP runtime 7.17, AMD Clang 24, `hipify-clang` and `hipify-perl` are part of the core install | **Packaging quirk:** this release installs to a plain `/opt/rocm`, not `/opt/rocm-<version>`, and `--gfxversion=auto` pulls every gfx target (19 GB). The tree was moved to `/mnt/models/opt/rocm` with `/opt/rocm` symlinked to it. `rocminfo` lists `gfx1151` / AMD Radeon 8060S. Old `hipify-clang`, `migraphx` package names no longer exist; see the `amdrocm-*` names |
| Disk | Root filesystem 480 GB, about 29 GB free after relocating caches (the `uv`, `pip`, and torch caches now live on `/mnt/models/cache` behind symlinks; note that `UV_CACHE_DIR` in `.bashrc` does not reach already-open shells, which is how 8 GB of wheels briefly landed on root). Second ext4 partition **`/mnt/models` (425 GB, 195 GB free)**, user-writable, holding Hugging Face (214 GB) and Ollama (17 GB) models | Put everything large on `/mnt/models` instead of root: `/opt/rocm-10.2.0` via symlink, `/opt/scale`, k3s state (`/var/lib/rancher`) and Intrinsic service volumes (`/var/lib/file-storage`) via bind mounts in `fstab`, Bazel output root, and the `uv`, `pip`, and torch caches via environment variables. Set this up **before** installing ROCm and k3s so nothing has to move later |
| Privileges | `sudo` requires a password; no non-interactive root | Package installs and the k3s setup must be run by the user, e.g. via `! sudo ...` in this session |
| k3s | **Installed 2026-11-25** with `intrinsic_runtime/setup_k3s.sh`: k3s `v1.36.2+k3s1`, Helm 4.2.3, k9s, istioctl 1.29.6, kubeconfig in `~/.kube/config` | **Finding:** the kubelet taints the node `disk-pressure` when its filesystem has under 10 percent free, which is 48 GB on this root. The first run timed out on Istio for exactly that reason. Fix applied: `/var/lib/kubelet` is bind-mounted onto `/mnt/models/var-lib/kubelet` (alongside `/var/lib/rancher` and `/var/lib/file-storage`), so the pressure check, pod logs, and emptyDirs all use the models drive. `setup_amd.sh` must do this before installing k3s on any IPC with a small root |
| Container runtime | No `docker` or `podman` on PATH | Standalone container tests use k3s's containerd (`k3s ctr`) or a pod |
| Bazel | Not on PATH | Install `bazelisk` for the repo build |
| HIP smoke test | **Passed 2026-11-25.** `hipcc --offload-arch=gfx1151` builds; a kernel over a `hipMallocManaged` buffer returns correct results with and without `HSA_XNACK=1`. `hipDeviceProp_t` reports `multiProcessorCount=20` (WGPs, i.e. 40 CUs), `warpSize=32`, `managedMemory=1`, `totalGlobalMem=103 GB` (GTT-backed pool, not the UMA carve-out) | Managed memory is safe for the perception kernels and for SCALE. CU-mask bit vectors must be checked against the 20-WGP count HIP exposes, not 40. Headers require `amdrocm-core-dev10.2-gfx1151`, which also pulled the BLAS, DNN, FFT, RAND, sparse, solver, and RCCL dev packages |
| MIGraphX and ONNX Runtime | **Installed and verified 2026-11-25** in `/mnt/models/venvs/amd-ort`: `migraphx==2.19.0+rocm10.2.0`, `migraphx-libs`, `onnxruntime==1.29.0`, `onnxruntime-ep-migraphx==1.0.0+rocm10.2.0`. ORT lists `MIGraphXExecutionProvider` with the 8060S as a GPU device; a static-shape Conv/ReLU/MatMul test graph runs on MIGraphX with 0.11 ms warm latency and matches the CPU provider to 2e-5 | In ROCm 10.x MIGraphX ships **only as pip wheels** from `stable.repo.amd.com/rocm/migraphx/whl-next/` and the ORT plugin from `stable.repo.amd.com/rocm/onnxruntime/whl-next/`; the Radeon 26.17 apt repo has no MIGraphX. With uv, pass `--index-strategy unsafe-best-match` or PyPI's unrelated `migraphx` name shadows AMD's. **Compiling the five-node test graph took 7.4 s**, so the `.mxr` cache in 2.3 is mandatory. The `migraphx` Python module needs `/opt/rocm/lib` on the loader path; `/etc/ld.so.conf.d/rocm.conf` was added |
| PyTorch | **Installed and verified 2026-11-25** in `/mnt/models/venvs/amd-torch`: `torch==2.15.0+rocm10.2.0` plus `amd-torch-device-gfx1151`, `amd-torch-device-gfx115x`, `rocm[libraries,device-gfx1151]==10.2.0` from `stable.repo.amd.com/rocm/whl-next/`. 2048^3 matmul: FP32 2.50 ms (6.9 TFLOPS), FP16 0.50 ms (34 TFLOPS), BF16 0.61 ms (28 TFLOPS); conv2d and scaled-dot-product attention run | ROCm 10 wheels are **kpack-split**: GPU kernels live in separate `.kpack` archives shipped by per-architecture packages. `torch` alone and `rocm[libraries]` alone both fail every launch with `hipErrorInvalidKernelFile`; the exact-arch extras (`torch[device-gfx1151]`, `rocm[...,device-gfx1151]`) are mandatory. FP32 is 5x slower than FP16 on this GPU, which settles the FP16 policy for the pose estimator |
| SCALE | Not installed | Spectral Compute's CUDA toolchain for AMD; `gfx1151` is a listed target; Free Edition licence allows commercial use. Install to compile unmodified CUDA on the 8060S (see 6.2) |
| NVIDIA hardware | **None available** | No CUDA golden outputs can be captured on NVIDIA; SCALE plus the OpenCV CPU paths are the references |
| Python | Repo pins 3.11 (`MODULE.bazel:245`); host has 3.12.3 | Backend containers carry their own venvs; ROCm wheels exist for 3.11 and 3.12 |
| Distribution | **Ubuntu 24.04.4 LTS** | Supported by ROCm 10.2.0 |
| Device permissions | `/dev/kfd` is `root:render` mode `0660`; `renderD128` is `root:render` `0660`; `card0` is `root:video` `0660`; user is in `render` and `video` | Containers need the groups or a udev rule to `0666`, as noted in 1.2 |

## 1. Platform: AMD GPU enablement on the cluster (workstream P)

### 1.1 What the NVIDIA setup does today

`intrinsic_runtime/setup_nvidia.sh` installs the open NVIDIA driver and the
NVIDIA container toolkit, makes `nvidia` the default containerd runtime for
k3s through a drop-in, installs the NVIDIA device plugin with Helm, and
configures **time slicing with 48 replicas** so that one physical GPU
satisfies many pods that each request `nvidia.com/gpu: 1`. `setup_k3s.sh`
checks for that configuration, and `uninstall_nvidia.sh` reverts it.

Four service manifests request the GPU: the inference service, the pose
estimator, the Gazebo simulator, and the GenICam camera service (for software
HDR). Three of them use the optional-GPU pattern (limit 1, request 0) so they
still schedule on CPU-only clusters. `intrinsic/assets/deploy/renderutil.go:194`
already allowlists `amd.com/gpu`.

### 1.2 AMD equivalent

- **Driver.** `amdgpu` is in-tree and already loaded; no DKMS, no proprietary
  runtime, no containerd runtime class. Containers need `/dev/kfd` and the
  `/dev/dri/renderD*` node plus membership in the `render` and `video`
  groups.
- **Device plugin and sharing.** AMD's own `ROCm/k8s-device-plugin` advertises
  `amd.com/gpu` as whole devices only and has **no time-slicing**; the
  feature requests (issues 69, 111, 143) are open and AMD's DRA maintainers
  have rejected "advertise the GPU several times" on principle. With one
  iGPU only one pod could hold the resource, and all four services would
  contend. The cluster facts that constrain the choice: k3s is pinned to
  `v1.36.2+k3s1` (`setup_k3s.sh:276`), so Kubernetes Dynamic Resource
  Allocation (DRA) is GA and containerd is 2.x with CDI enabled by default;
  all service assets deploy into the single namespace `app-resources`
  (`renderutil.go:80`); the renderer already decides GPU handling in
  `normalizeGpuRequirements` (`renderutil.go:510`) from a `HasGpu` flag that
  `clusterconfig.HasGpu` derives from the NVIDIA GPU operator.

  Options, researched November 2026:

  | Option | How it shares | Isolation | Pod spec change | Status on RDNA / APU |
  |---|---|---|---|---|
  | **A. Generic device plugin** (`squat/generic-device-plugin`) advertising `amd.com/gpu` with `count: 48` and mounting `/dev/kfd` plus `/dev/dri/renderD*` and `card*` per allocation | Same device handed to every requester; exact behavioural match of NVIDIA's 48-replica time slicing | None (same as NVIDIA time slicing) | None; manifests keep `limits: amd.com/gpu: 1` | Vendor-neutral, works anywhere `/dev/kfd` exists; the AMD maintainers' objection (a third-party root DaemonSet) is moot on a single-node IPC |
  | **B. AMD GPU DRA driver** (`ROCm/k8s-gpu-dra-driver`) with one pre-created `ResourceClaim` that every GPU pod references by `resourceClaimName` | All pods referencing the claim land on the one GPU; documented as supported, field-reported working on Radeon AI PRO R9700 (RDNA 4) | None (unaccounted sharing); per-claim memory accounting via consumable capacity (`WholeGPUSharing`, issue 127) is proposed, not shipped | Yes: pods carry `resourceClaims` instead of `resources.limits`; the renderer must emit them | AMD-official; Ryzen AI iGPU support is under discussion (issue 141); a whole GPU can hold only one claim, so all sharers must be in one namespace, which `app-resources` satisfies |
  | **C. HAMi `amd-device-plugin`** with HAMi scheduler and webhook | Publishes each GPU `splitCount` times; pods set `amd.com/gpucores` and `amd.com/gpumem`; CU mask via `HSA_CU_MASK`, VRAM cap via an `LD_AUDIT` hook and the `dmem` cgroup on kernel 6.14+ | Yes, static CU partition plus memory cap | Yes: every sharing pod must declare `gpucores` below 100 or it books the whole GPU | Pre-1.0 (0.0.x); APUs addressed by index since v0.0.2; validated on Instinct and RX 9060 XT, not on Strix Halo |
  | D. Host-path `/dev/kfd` and `/dev/dri` volumes | Bypasses scheduling | None | Needs `privileged` for device cgroup access; the manifest proto has `privileged` but no device fields | Works, but privileged pods for four services is a step backwards |
  | E. `ipsupport-llc/dra-driver-dri` (VRAM-fractional DRA for DRM render nodes) | Shares by `vram` request | Memory only | DRA claims | Exposes only the render node, not `/dev/kfd`; usable for Gazebo rendering, not for ROCm compute |

  **Decision: A now, B as the target, C only if isolation is ever needed.**
  Option A was validated on this machine on 2026-11-25: two pods shared the
  iGPU concurrently through `amd.com/gpu` with 48 replicas (see Phase 0).
  Option A reproduces today's semantics exactly, needs one DaemonSet
  manifest in `setup_amd.sh`, and leaves every service manifest untouched
  apart from the resource name. It is also the only option that lets the
  camera service, Gazebo, the inference service, and the pose estimator run
  concurrently on day one without touching the pod-spec generator. Option B
  is the AMD-supported direction and should replace A once two things are
  done: the renderer learns to emit a `resourceClaims` reference to a
  cluster-managed `shared-igpu` claim in `app-resources`, and the driver's
  iGPU support is confirmed on `gfx1151`. Option C's static CU partitioning
  is the wrong fit for an APU whose workloads are bursty and sequential; a
  pose estimator pinned to a quarter of 40 CUs would be unusable. It stays on
  the list for a cluster that must guarantee memory to one tenant.

  Minimal generic-device-plugin configuration for option A (one group so
  each allocation mounts all nodes together):

  ```yaml
  - name: gpu            # advertised as amd.com/gpu
    count: 48
    groups:
      - paths:
          - path: /dev/kfd
          - path: /dev/dri/renderD128
          - path: /dev/dri/card1
  ```

  The device nodes are owned by `render` and `video`. The manifest proto's
  `SecurityContext` offers capabilities and `privileged` but no supplemental
  groups, so `setup_amd.sh` installs a udev rule that makes `/dev/kfd` and
  the render node mode `0666` on the IPC (this machine already has
  `/dev/accel/accel0` at `0666`; `/dev/kfd` must be checked). Adding
  `supplemental_groups` to `PodSecurityContext` is the clean follow-up.

- **Resource name.** Two routes, choose one in Phase 0:
  1. **Renderer mapping (preferred).** Extend `ClusterParams` with the GPU
     resource name the cluster advertises, detected from node allocatable
     (`amd.com/gpu` under option A), and make `normalizeGpuRequirements`
     rewrite `nvidia.com/gpu` keys to it. `clusterconfig.HasGpu` currently
     means "has the NVIDIA GPU operator" and must learn the AMD case.
     Upstream manifests stay unchanged; one change in one file covers all
     four services. Under option B the same function emits a claim reference
     instead of a limit.
  2. Per-vendor manifests or a vendor-neutral resource name in the manifest
     proto. More invasive, cleaner long term.
- **Environment variables.** `NVIDIA_DRIVER_CAPABILITIES` in the Gazebo
  manifest and `TF_GPU_ALLOCATOR=cuda_malloc_async` in the inference manifest
  are inert on AMD; remove them in the AMD variants or let the renderer drop
  them.
- **Scripts.** New `setup_amd.sh`: verify `amdgpu` and `/dev/kfd`, optionally
  install ROCm user space on the host (not required for containers), install
  the chosen device plugin with Helm, verify with a `rocminfo` pod. New
  `uninstall_amd.sh`; `setup_k3s.sh` gains `check_amd_support`.
- **Real-time kernel.** Intrinsic's `real` mode uses PREEMPT_RT. `amdgpu`
  plus ROCm user space on an RT kernel is untested; validate on the IPC image
  before anything else depends on it.

### 1.3 Compute-unit masking: partitioning the iGPU without a scheduler

ROCm lets a process, or a single stream, restrict itself to a subset of the
GPU's compute units. This is independent of Kubernetes and works on top of
option A's unmetered sharing, so the services can be given deliberate shares
of the 40 CUs by configuration alone:

| Mechanism | Scope | How |
|---|---|---|
| `HSA_CU_MASK` | Every queue the process creates, set in the driver layer; also applies to profiled queues | Env var, grammar `GPU_list:CU_list`, e.g. `HSA_CU_MASK=0:0-15` or `0:0x337F`; GPU index is after `ROCR_VISIBLE_DEVICES` reordering |
| `ROC_GLOBAL_CU_MASK` | Queues created by the HIP and OpenCL runtimes | Env var, bare bitmask, e.g. `0xffff` for 16 CUs |
| `hipExtStreamCreateWithCUMask` | One HIP stream, which gets its own dedicated hardware queue | API call with a bit vector, 32 CUs per word; companion `hipExtStreamGetCUMask` |

Constraints that matter on the 8060S:

- **WGP granularity.** RDNA pairs CUs into work-group processors; disabling a
  single CU of a WGP is invalid, so masks must cover both CUs of each pair.
  Use masks of even length aligned to pairs, e.g. `0:0-7` for 8 CUs, not
  `0:0-6`.
- **Compute only.** The masks affect ROCm compute queues, not graphics. Gazebo
  renders through Mesa and is unaffected; the inference service, the HIP HDR
  kernels, and the pose estimator are affected.
- **Static.** A process keeps its mask for life. Masks partition compute, not
  memory bandwidth or VRAM; dispatch contention between processes remains.
- **Env vars are already expressible.** Every service manifest supports
  `env_vars`, so a per-service CU budget needs no proto or renderer change.
  Per-stream masks inside a process need code, and are the right tool in the
  HIP HDR path (section 3) and in the pose estimator's native runner
  (section 4) if they must leave headroom for another service while they run.

How the plan uses it:

- **Default: no mask.** Any one service gets all 40 CUs; sharing is by time,
  as on NVIDIA today. This is the right default because the workloads are
  bursty and mostly sequential.
- **Latency protection.** When the camera service's software HDR must meet a
  capture deadline while the pose estimator is busy, give the pose estimator
  `HSA_CU_MASK=0:0-31` (32 CUs) and leave 8 CUs free, or create the HDR
  stream with a mask on the remaining CUs. Whether this helps or merely slows
  everything is a Phase 5 measurement, since the memory bus is shared either
  way.
- **Isolation without HAMi.** For a deployment that wants fixed shares, the
  masks give HAMi's compute partitioning with zero extra components; what
  they do not give is VRAM capping or scheduler accounting.
- **Benchmark knob.** Phase 1 runs each GPU workload at 40, 32, 24, and 16
  CUs to learn how much of the iGPU each one actually needs; this
  calibrates both the placement thresholds in 2.4 and the masks above.

## 2. ML inference service (workstream 1)

### 2.1 As it exists today

```mermaid
flowchart LR
    subgraph clients
      S[Skills / perception services]
    end
    S -- "grpc://inference.GRPCInferenceService (OIP)" --> P
    subgraph pod["inference_service pod"]
      P[inference_service_main.py<br/>proxy + ServiceState] -- "unix:///dev/shm/triton.sock (OIP + Triton repo RPCs)" --> T[nvcr.io/nvidia/tritonserver:26.07-py3]
      P -- "/models (emptyDir)" --- T
    end
    P -- "InstalledAssets / DataAssets / CAS" --> IA[Intrinsic asset services]
```

- `intrinsic_inference/assets/inference_service/inference_service_main.py`
  wires a thin Python proxy to a stock Triton container over a Unix socket in
  `/dev/shm`; model files live in `/models`.
- `inference_service.py` implements Triton's `GRPCInferenceService` servicer,
  which is the Open Inference Protocol (OIP) gRPC service, plus the Intrinsic
  `ServiceState` API. All inference RPCs are forwarded verbatim.
- `intrinsic_inference/core/inference_runner.py` is **Triton-specific**: Triton
  stub, `ServerLive`/`ServerReady` wait, `backend_config` unpacked as a Triton
  `ModelConfig`, and a system shared-memory fast path using Triton's
  `SystemSharedMemoryRegister` RPCs.
- `intrinsic_inference/core/model_controller_base.py` is **backend-agnostic**:
  reconciliation, slots, retries, backoff. Subclasses implement only
  `_load_model_impl` and `_unload_model_impl`. `model_controller_triton.py` is
  123 lines.
- `intrinsic_inference/core/v1/ml_model.proto`: `MlModel.backend_config` is a
  `google.protobuf.Any`, documented as the extension point for other backends.
- `intrinsic_mlmodel.bzl` and `backend_parsers.py` accept only
  `backend = "triton"`.
- Consumers (e.g. `ioc_pose_estimator`) depend on
  `grpc://inference.GRPCInferenceService` and never see Triton.
- Presubmit uses a CPU-only Triton image; the GPU image runs only in
  scheduled integration tests.

### 2.2 Target: Triton plus a ROCm 10.2 Python layer, keep everything else

```mermaid
flowchart TD
    A[Skills / perception services] -->|OIP gRPC| B[inference_service proxy - unchanged]
    B -->|OIP + Triton repo RPCs over unix socket| C{Triton image, one per service asset}
    C --> F[nvcr.io tritonserver - NVIDIA asset, unchanged]
    C --> E[Triton + ROCm 10.2 layer - AMD asset]
    E --> E1[Python backend: model.py<br/>ONNX Runtime 1.29 + MIGraphX plugin EP -> iGPU]
    E --> E2[Python backend: model.py<br/>PyTorch 2.15 ROCm -> iGPU]
    E1 --> H[ROCm 10.2 user space in the layer, /dev/kfd + /dev/dri]
    E2 --> H
```

Design decisions (revised 2026-11-25 evening, after the 7.2 image was rejected):

1. **Nothing in the repository selects an execution provider.** The proxy,
   `InferenceRunner`, `ModelControllerTriton`, the `MlModel` proto and the
   `intrinsic_mlmodel` tooling are backend-neutral; models are data assets
   outside the repository. The NVIDIA-specific pieces are the Triton image
   and the `nvidia.com/gpu` resource.
2. **No prebuilt Triton exists for ROCm 10.2** (AMD's fork is 7.2 only,
   upstream Triton has no ROCm), and building the fork against 10.2 would
   also mean porting its ONNX Runtime backend to the plugin EP. Triton's
   **Python backend** needs neither: it runs the ROCm 10.2 wheels that are
   already validated on this machine. The AMD image is therefore a Triton
   image plus one layer with those wheels.
3. **Base image.** The repository's CPU-only Triton image
   (`gcr.io/giza-workcells/tritonserver-base:25.06-py3-cpu-v3`) is the ideal
   base but the registry refuses unauthenticated pulls from this machine.
   Until Intrinsic grants access or a CPU-only Triton is built from source
   (`build.py --backend=python`, no GPU), the base is upstream
   `nvcr.io/nvidia/tritonserver:26.07-py3`, which the repository already
   pulls. It carries CUDA libraries that stay unused and **no ROCm user
   space**, so the 10.2 rule holds; the slim source-built base is step 2's
   follow-up, not a blocker.
4. **Models exchange the execution provider in their own `model.py`.** A
   reference `onnxruntime_migraphx_model.py` (Python backend) loads
   `model.onnx` from the version directory, registers the MIGraphX plugin
   EP, pins free dimensions, caches the compiled program as an EP-context
   file on the persistent volume, and maps Triton tensors to numpy. Model
   assets built with `intrinsic_mlmodel(backend = "triton")` use it by
   listing it as their `model.py`; `config.pbtxt` says `backend: "python"`.
   PyTorch models do the same with `torch.device("cuda")` on ROCm.
5. **Wheels are a Bazel pip hub**, `amd_rocm_pip_deps`, Python 3.12 (the
   Triton image's interpreter), from a hashed lock resolved against
   `stable.repo.amd.com/rocm/{whl-next,migraphx/whl-next,onnxruntime/whl-next}`.
   The layer is built with rules_python's `whl_filegroup` and `pkg_tar` into
   `/opt/amd/site-packages`, exported through `PYTHONPATH`. The same hub
   serves the pose estimator image (4.2).
6. **A custom OIP server is out**, as before.

### 2.3 Running ONNX and PyTorch models on the iGPU

ONNX Runtime on AMD changed recently:

- `ROCMExecutionProvider` was removed in ONNX Runtime 1.23. Guides using it
  are obsolete.
- `MIGraphXExecutionProvider` is the only ONNX Runtime GPU path on AMD. Since
  ROCm 10 it ships as an **out-of-tree plugin EP** (`onnxruntime-ep-migraphx`)
  paired with stock `onnxruntime~=1.29` and `migraphx-libs`. Plugin EPs are
  registered with the EP library API and attached per device; they do not
  appear in `get_available_providers()`.
- ROCm 10.2 lists MIGraphX 2.19 for `gfx1151`; at least one project runs ORT
  1.29 plus the plugin on an 8060S.

| Route | What it is | Fit |
|---|---|---|
| A. ORT 1.29 + MIGraphX plugin EP, CPU EP fallback | Stock ORT with AMD's plugin registered at startup | Validated on the machine (Phase 0); the API a custom server or the pose estimator would use. Not the inference service path |
| B. MIGraphX C++ or Python API directly | `parse_onnx` → `compile(gpu)` → `run`; compiled program saved as `.mxr` | **Recommended for the pose estimator's native runner** (section 4), where a C++ engine API replaces TensorRT one to one |
| C. AMD Triton fork, `onnxruntime` backend, MIGraphX accelerator | Triton `config.pbtxt` selects MIGraphX | **The inference service path** (2.2): zero code changes in the service, the model config exchanges the provider |
| D. Legacy `onnxruntime-rocm` 1.22.1 with `HSA_OVERRIDE_GFX_VERSION=11.0.0` | Deprecated ROCm EP on gfx1100 kernels | Rejected (violates 0.1) |

Route A, as validated in the `amd-inference` venv (ORT 1.29 silently falls back to the CPU provider if the plugin is attached through the `providers=` list or an option name is unknown; attach it with `add_provider_for_devices` and check `get_providers()` afterwards):

```python
import onnxruntime as ort

ort.register_execution_provider_library(
    "MIGraphX", "/path/to/libonnxruntime_providers_migraphx.so")

so = ort.SessionOptions()
gpu_devices = [d for d in ort.get_ep_devices()
               if d.ep_name == "MIGraphXExecutionProvider"]
so.add_provider_for_devices(
    gpu_devices,
    {"device_id": "0",
     "migraphx_exhaustive_tune": "0",
     "migraphx_save_compiled_model": "1",
     "migraphx_save_model_path": "/models/<name>/<version>/model.mxr"})
session = ort.InferenceSession("model.onnx", so)   # CPU EP is implicit fallback

so_cpu = ort.SessionOptions()
so_cpu.intra_op_num_threads = cpu_limit
so_cpu.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
session_cpu = ort.InferenceSession("model_int8.onnx", so_cpu,
                                   providers=["CPUExecutionProvider"])
```

Backend obligations: persist the MIGraphX `.mxr` next to the model (the
`/models` emptyDir loses it on restart; use a persistent volume or ship the
artefact), export static shapes (MIGraphX is weak on dynamic shapes), log the
per-node EP assignment and fail a `device=GPU` model that landed on the CPU.

PyTorch on the iGPU: `torch==2.15.0+rocm10.2.0` from
`stable.repo.amd.com/rocm/whl-next/` (the only index that carries it), never
the pytorch.org ROCm wheels (built for `gfx1100`, segfault on `gfx1151`) and
not TheRock nightlies. **Always install with the per-architecture extras**,
`torch[device-gfx1151]` and `rocm[libraries,device-gfx1151]`: ROCm 10 wheels
keep GPU kernels in separate `.kpack` archives and without them every kernel
launch fails with `hipErrorInvalidKernelFile`. With uv, pass
`--index-strategy unsafe-best-match` so AMD's index is consulted after PyPI. The iGPU appears as `torch.device("cuda")`. Set
`TORCH_ROCM_AOTRITON_ENABLE_EXPERIMENTAL=1` for fused attention; test bf16
against fp16 and fp32; decide `HSA_XNACK` for managed memory by measurement.

### 2.4 Placement policy: iGPU by default, CPU for small models

| `device` | Behaviour |
|---|---|
| `GPU` (default) | ORT: MIGraphX EP first, CPU EP fallback per node. PyTorch: `cuda:0` |
| `CPU` | ORT: CPU EP only. PyTorch: CPU. No GPU memory, no compile step |
| `AUTO` | Warm-up benchmark in both placements at load; keep the lower p50; report the choice in `ModelMetadata` |

Guidance for explicit `CPU`, to be calibrated in Phase 1: under roughly 10
million parameters or CPU latency already in the low single-digit
milliseconds; rare or variable-shape invocations; anything on a tight
real-time deadline. A third knob sits between GPU and CPU: a model placed on
the GPU can be confined to a CU subset through the backend's `HSA_CU_MASK`
(1.3), which is how a small but latency-sensitive model can share the iGPU
with a heavy one without being starved. CPU details: ORT CPU EP with `intra_op_num_threads` from
the container CPU limit, INT8 exports to use Zen 5's VNNI path, PyTorch
`set_num_threads` likewise, and the pod pinned away from the cores reserved
for real-time control.

### 2.5 Code changes and validation

| File | Change | Status |
|---|---|---|
| `intrinsic_inference/assets/inference_service/BUILD` | `container_image triton_inference_server_amd_image` (Triton base + ROCm 10.2 layer), `intrinsic_service inference_service_amd_asset` reusing the proxy image | asset and image targets exist; the wheel layer is being added |
| `inference_service_amd.manifest.textproto` | Copy of the NVIDIA manifest: AMD image, `amd.com/gpu` limit 1 / request 0, persistent `migraphx-cache` host path for EP-context files | done |
| `bazel/rocm/requirements_rocm_10_2.txt`, `MODULE.bazel` | hashed lock and `pip.parse` hub `amd_rocm_pip_deps` (Python 3.12) | lock resolving |
| `intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py` | reference Python-backend model for ONNX on the MIGraphX EP | next |
| everything else | unchanged | |

Validation on this machine: build `inference_service_amd_asset`, import the
images into k3s, `inctl asset install`, add the service instance, install a
small ONNX model asset that uses the reference `model.py`, call `ModelInfer`
through the proxy and compare with ONNX Runtime CPU; `amd-smi` must show the
GPU busy during the call. The MIGraphX 7.2 image and the `smallnet` test pod
that targeted it are withdrawn.

## 3. Perception GPU kernels and software HDR (workstream 2)

### 3.1 Inventory

Packages `cuda_utils`, `cuda_image_proc`, `cuda_hdr` under
`intrinsic_perception/intrinsic/perception/gpu/`. Consumer:
`//intrinsic_perception/intrinsic/perception/core:hdr_utils`, used by the
camera service's `software_hdr` and `genicam_image_source`, which is why the
GenICam camera manifest requests a GPU. `hdr_utils.cc` dispatches to the GPU
when `GpuIsAvailable()` and otherwise to `ComputeHdrMertensCpu` (OpenCV).

Complete CUDA API surface (grep-verified; nothing else is used):

| Category | Symbols | HIP equivalent | hipify handles |
|---|---|---|---|
| Memory | `cudaMallocManaged` (3), `cudaFree` (3), `cudaMemcpy` (11) + 3 kinds, `cudaMemset` (1) | `hip*` | Yes |
| Sync | `cudaStreamSynchronize(nullptr)` (16) | `hipStreamSynchronize` | Yes |
| Errors | `cudaError_t`, `cudaSuccess`, `cudaPeekAtLastError`, `cudaGetLastError`, `cudaGetErrorString` | `hip*` | Yes |
| Device info | `cudaGetDeviceCount`, `cudaGetDeviceProperties`, `cudaDeviceProp`, `cudaDriverGetVersion`, `cudaRuntimeGetVersion` | `hip*`, same fields | Yes |
| Channel desc | `cudaChannelFormatDesc`, `cudaChannelFormatKind*`, `channel_descriptor.h`, `half2` | `hip*`, `hip/channel_descriptor.h`, `hip/hip_fp16.h` | Yes; dead code, delete |
| Kernel language | 16 `__global__`, 29 `__device__`, 9 `__shared__`, 12 `__syncthreads`, 20 `<<<>>>`, `dim3`, index builtins, `__forceinline__`, `#pragma unroll` | Identical | No change |
| Device math | `powf`, `expf`, `sqrtf`, `fabsf`, `rintf`, `min`, `max` | Identical | No change |
| Libraries | one `thrust::device_vector` probe; `@cuda//:curand_headers` unused | rocThrust; drop cuRAND | Bazel dep |
| Headers | seven CUDA headers | `hip/hip_runtime.h` | Yes; verify `device_types.h` |

Not present: inline PTX, textures, atomics, non-null streams, events,
cooperative groups, dynamic shared memory, `__launch_bounds__`, `__shfl*`,
`warpSize` logic.

### 3.2 Tool: hipify-clang

hipify-clang parses the sources with Clang into an AST and rewrites from
there. It fits because all 16 kernels are templates with `extern template`
declarations and explicit instantiations, every runtime call goes through the
`CUDA_CHECK`/`RETURN_IF_CUDA_ERROR` macros, and `--examine --print-stats-csv`
gives an exact per-identifier report usable as a CI gate.

Prerequisites: `hipify-clang` from ROCm 10.2.0 (CUDA 7.0 to 13.2); the CUDA 12.8.1
toolkit already fetched by `rules_cuda` as `cuda_12_8_1` for parsing
(`--cuda-path`); `-std=c++20` from `.bazelrc:28`; include paths for abseil,
`intrinsic_sdk`, `intrinsic_perception` and the `strip_include_prefix` roots
(a compilation database via `hedron_compile_commands` is the easiest route,
not in the repo yet); `-x cuda` after `--` for the `.cu.cc` suffix.

```bash
hipify-clang --examine --print-stats-csv \
  --cuda-path="$(bazel info output_base)/external/<cuda_12_8_1>" \
  -I intrinsic_perception -I intrinsic_sdk -I "$ABSL_INCLUDE" \
  intrinsic_perception/intrinsic/perception/gpu/*/*.h \
  intrinsic_perception/intrinsic/perception/gpu/*/*.cc \
  -- -std=c++20 -x cuda
hipify-clang --inplace ...same flags...
hipcc --offload-arch=gfx1151 -std=c++20 -c <converted .cu.cc>
```

### 3.3 Source and Bazel strategy

| Option | Pros | Cons |
|---|---|---|
| A. One-shot `--inplace`; HIP becomes canonical; NVIDIA builds via `HIP_PLATFORM=nvidia` | One tree, one conversion | NVIDIA build gains a HIP header dependency; large diff |
| B. Build-time conversion: Starlark rule runs hipify-clang hermetically, output compiled with `-x hip`; CUDA stays canonical | Zero churn for NVIDIA; BUILD-only diff; what PyTorch does | hipify-clang and the CUDA toolkit become build inputs for the HIP configuration |

**A for the Phase 1 prototype, B for integration.** Build-time rule sketch:
`hipified_sources` (inputs: CUDA `srcs`/`hdrs`, transitive `CcInfo` include
closure, `cuda_12_8_1`, hermetic ROCm tarball with hipify-clang; outputs
`<name>.hip.cc`/`.hip.h`), then `hip_library` = `cc_library` with
`-x hip --offload-arch=gfx1151 --rocm-path=<hermetic> -D__HIP_PLATFORM_AMD__`
linking `libamdhip64`. The existing `cuda_library` macro in
`bazel/cc_macros.bzl` dispatches on `//bazel:gpu_backend = cuda | hip | none`
so BUILD files in the GPU packages do not change. Mirror `.bazelrc:123` with
`--offload-arch=gfx1151,gfx1150,gfx1100`. Alternatives considered:
`rocm_library` from `rules_ml_toolchain` (XLA lineage, TensorFlow-flavoured
flags) and `rules_ll` (Nix-based).

**Source changes required: none.** Verified 2026-11-25 on the untouched
sources: hipify-clang converts all 25 files, and the result compiles for
`gfx1151` with `hipcc` given a single forwarding header on the HIP include
path, `device_types.h` containing `#include <hip/hip_runtime.h>`, because
that is the one CUDA header hipify-clang does not map. The same untouched
sources compile with SCALE given a single forwarding header on its include
path, `channel_descriptor.h` containing `#include <cuda_runtime.h>`, because
SCALE ships no texture channel-descriptor header. Both shims live in the
build rules, not in the perception tree. The CUDA code stays byte-identical
for NVIDIA.

Optional upstream hygiene, explicitly **not** part of the port: the unused
`half2` channel-descriptor specialisation (the only user of
`channel_descriptor.h`), the unused `GenerateWarpSyncMask` helper that
assumes 32 lanes, the thrust-based architecture probe, and the unused
cuRAND dependency. Each would be a separate, independent change for
Intrinsic to accept or reject.

Portability notes: managed memory is the only allocation path (pinned
zero-copy without `HSA_XNACK=1`, page migration with it; both correct on an
APU, measure); sixteen per-kernel null-stream syncs are legal but slow; all
block sizes are within 1024 threads; FP32 kernels on a GPU that is markedly
faster at FP16; ULP differences in `powf`/`expf` mean tolerance-based tests.

### 3.4 Test design: HIP port versus CUDA-on-SCALE, accuracy and performance

One Bazel test binary per package, built under both `--//bazel:gpu_backend`
values, so the same source runs the kernels through HIP on the 8060S and,
in the SCALE configuration, through the unmodified CUDA on the same GPU.
OpenCV, already a dependency of `hdr_utils`, is the third, vendor-neutral
reference.

**Targets and references**

| Test | Functions under test | Reference |
|---|---|---|
| `cuda_image_proc:pixelwise_test` | `Cast`, `RoundThenCast`, `Clamp`, `Add`, `Subtract`, `ConvertImage` | Direct NumPy-style host loop (exact) |
| `cuda_image_proc:resize_test` | `Downsample2x2`, `Upsample2x2` | `cv::resize` with `INTER_AREA` / nearest plus zero-fill, matched to the kernel's definition |
| `cuda_image_proc:smooth_test` | `SmoothImageWithGaussian5x5`, fused downsample and upsample variants, every `BorderType` | `cv::sepFilter2D` with kernel `[1 4 6 4 1]/16` and the matching `cv::BORDER_*` |
| `cuda_image_proc:pyramid_test` | Gaussian and Laplacian pyramids | `cv::buildPyramid` and reconstruction identity (`pyrUp(level+1) + laplacian == level`) |
| `cuda_hdr:hdr_mertens_test` | `ComputeHdrMertens` on 3 and 5 exposures, gray and RGB, float and uint8 | `ComputeHdrMertensCpu` (OpenCV `MergeMertens`) |

**Inputs.** Deterministic synthetic images generated in the test from a fixed
seed: a horizontal and vertical gradient, a checkerboard with 1, 2, and 7 pixel
periods, uniform noise, and a bright-disc-on-dark-field exposure stack. Sizes
`1x1`, `2x3`, `17x13`, `640x480`, and `1920x1200`, covering odd dimensions and
one block-boundary case per kernel block size (`32`, `12+4`, `14+2`). No image
files are checked in.

**Accuracy metrics**, computed per output image and asserted per dtype:

| dtype | Max absolute error | Mean absolute error | Fraction of pixels differing |
|---|---|---|---|
| `uint8` | 1 LSB | 0.01 | 1 percent |
| `int16` | 1 LSB | 0.01 | 1 percent |
| `float32` | 1e-4 relative to range | 1e-6 | n/a |
| HDR fusion result | 2 LSB (`uint8`), 1e-3 (`float`) | 0.05 | 2 percent |

Tolerances start at these values and are calibrated in Phase 1 by running the
SCALE build first: whatever SCALE-compiled CUDA differs from OpenCV by sets the
floor, because the port cannot be expected to beat the original. The HIP
build must then agree with SCALE to within half of that floor. `powf` and
`expf` in the HDR weight map are the expected source of the only non-trivial
differences.

**Golden files.** When run with `--dump_golden=<dir>`, the SCALE configuration
writes every output as raw `.npy`. The HIP configuration, run with
`--golden=<dir>`, adds a fourth comparison against those files. Goldens are
artefacts of a CI step, not checked-in data, so the repository stays free of
binaries and the comparison always reflects the current source.

**Performance metrics.** Each test also times its kernels, gated behind
`--benchmark` so presubmit stays fast:

- Timing by device events (`cudaEvent` / `hipEvent`) around the public call,
  which includes the per-kernel null-stream synchronisation the code does
  today, so the number reflects what the camera service actually pays.
- 10 warm-up calls, then 200 timed calls; report p50, p90, p99, and
  throughput in megapixels per second for `640x480` and `1920x1200`.
- Memory: peak device allocation via `cudaMemGetInfo` / `hipMemGetInfo`
  before and after, to catch leaks across repeated calls.
- Output as one JSON line per kernel, size, dtype, and backend, written to
  `--benchmark_out=<file>`; a small script joins the SCALE and HIP files into
  the comparison table for the Phase 4 report.

**Acceptance.** HIP within tolerance on every accuracy row; HIP p50 within
1.5x of SCALE p50 for every kernel at `1920x1200`, with slower cases listed
by name rather than failing the build, since SCALE's runtime is not a
performance reference for HIP, only a correctness one. A CU-mask variant
(`HSA_CU_MASK=0:0-15`) runs the same benchmark once to feed section 1.3.

### 3.5 Camera service consequence

Once `hdr_utils` links the HIP build, the camera service image needs the HIP
runtime library and the GPU device, and its manifest's `nvidia.com/gpu`
request follows the platform decision in 1.2. The CPU OpenCV path remains the
fallback when no GPU is present, exactly as today.

## 4. Pose estimator: FoundationPose, SAM 3, FoundationStereo (workstream 3)

### 4.1 What runs on the GPU today (audited 2026-11-25 from the fetched sources)

Seven TensorRT engines compiled at startup from ONNX, plus hand-written CUDA:

| Stage | Engine | Source ONNX | Role |
|---|---|---|---|
| Depth (when no hardware depth) | FoundationStereo | `deployable_foundation_stereo_s_dynamic_v2.0.onnx` | Disparity from a rectified pair at 640 by 416 |
| Detection | SAM 3 vision encoder | `sam3_vision_encoder.onnx`, 1.7 GB | ViT-Huge features of the 1008 by 1008 frame; the heaviest step |
| Detection | SAM 3 text encoder | `sam3_text_encoder.onnx`, 1.35 GB | Prompt embedding |
| Detection | SAM 3 box decoder, mask decoder | `sam3_box_decoder.onnx`, `sam3_mask_decoder.onnx` | Proposals and per-instance masks |
| Pose | FoundationPose refiner | `refiner_net.onnx` | Iterative SE(3) correction; 252 hypotheses in batches of 42, 5 iterations |
| Pose | FoundationPose scorer | `score_net.onnx` | Hypothesis scoring, always full batch |

Native library `intrinsic-opensource/foundation-pose-inference-library`
(`32d1122`, fetched to the Bazel output base, built by
`intrinsic/production/external/foundation_pose_inference_library.BUILD.bazel`
with `rules_cuda`'s `cuda_library` plus TensorRT headers and `nvinfer`
stubs):

| File | Lines | GPU content | hipify-clang `--examine` |
|---|---|---|---|
| `src/cuda_pipeline.cu` | 876 | crop, resize, normalise, batch; mesh upload; 15 kernels in total with the renderer | 286 CUDA refs, **0 unconverted** |
| `src/builtin_raster_renderer.cu` + `src/raster_kernels.cuh` | 215 + header | CAD rasterizer per hypothesis; `atomicMin` x2, `atomicAdd`, `__syncthreads`, one `__shared__` buffer, no textures, no warp intrinsics, no inline asm | 101 refs, **0 unconverted** |
| `src/tensorrt_runner.cu` | 534 | TensorRT C++ API (`IBuilder`, `INetworkDefinition`, `nvonnxparser::IParser`, `IBuilderConfig` with `BuilderFlag` FP16/BF16/TF32 and `MemoryPoolType::kWORKSPACE`, `IOptimizationProfile`, `IRuntime`, `ICudaEngine`, `IExecutionContext`, `IHostMemory`), plan cache | 12 CUDA refs converted; the TensorRT API has no HIP counterpart: **rewrite** |
| `src/foundation_pose.cpp`, `device_buffer.cpp`, `c_api.cpp` and the headers `cuda_pipeline.hpp`, `device_buffer.hpp`, `inference_runner.hpp`, `tensorrt_runner.hpp` | 552, 85, 544 | host-side `cuda*` runtime calls (28, 9, 6 refs) | hipified like the `.cu` files |
| `src/nvdiffrast_renderer.cu` | 187 | optional plugin against NVIDIA-licensed nvdiffrast sources; not in the Bazel build | not ported; the built-in rasterizer is the production renderer |

The renderer sits behind `include/foundation_pose_nvidia/renderer.hpp` and
the engine behind `inference_runner.hpp` (`IInferenceRunner`), so the port
replaces implementations, not interfaces. Python reaches the library only
through ctypes (`foundation_pose_nvidia/bindings`, 16 `fp_*` C functions);
no CUDA there.

Python package `intrinsic-opensource/foundationpose_perception_pipeline`
(`cd4965a`): exactly two modules touch the GPU, `inference/trt.py`
(`TRTEngine`: `__init__(engine_path, device_id)`, `infer(feed,
device_outputs=False)`, `input_names`, `engine.get_tensor_shape`,
`engine.get_tensor_profile_shape`, `release()`; `tensorrt` plus
`cuda.bindings.runtime` for `cudaMalloc`, `cudaMemcpy`, streams) and
`inference/trt_build.py` (fingerprinted `{model}__{hash}.plan` cache with a
`.plan.json` sidecar keyed on profiles, precision, TensorRT version, GPU).
`sam3/trt_processor.py` and `stereo/trt_processor.py` only call that
interface with numpy arrays. In the service itself, `util/environment.py`
preloads `libnvinfer*`, `libcudart`, `libnvrtc`, and
`nvidia_pose_estimator_service.py` calls `cudart.cudaDeviceSynchronize()` in
`_clear_gpu_cache` (already wrapped in try/except). The image base is
`nvcr.io/nvidia/tensorrt`; the manifest requests `nvidia.com/gpu`.

### 4.2 Port design

The models are already ONNX, so nothing is re-exported except SAM 3, whose
export script is in the repo. The work is one TensorRT-to-MIGraphX runner
rewrite, one Python engine class, and build-time hipification of the rest.

| Piece | Today | AMD | Approach |
|---|---|---|---|
| Renderer, pipeline, host CUDA code | `.cu`, `.cuh`, `.cpp` with `cuda*` calls | HIP | **Zero source edits.** Patch `foundation_pose_inference_library.BUILD.bazel` to load `cuda_library` from `//bazel:cc_macros.bzl` instead of `@rules_cuda`; that macro already produces the CUDA, HIP (hipify-clang at build time) and SCALE variants behind `--//bazel:gpu_backend`. The host `.cpp` files and headers move into the same `cuda_library` so they are hipified too, and `cc_binary` links the bundling target. The `//bazel:hip_managed_pool` is not needed here (the library uses `cudaMalloc`, not managed memory) |
| Engine runtime (native) | `tensorrt_runner.cu` | `src/migraphx_runner.cc` implementing `IInferenceRunner` | **Rewrite, same shape.** `nvonnxparser` + `IBuilder` → `migraphx::parse_onnx(path, onnx_options)` with `set_input_parameter_shape` for the batch (refiner 42, scorer 252, both static); `BuilderFlag::kFP16` → `migraphx::quantize_fp16(program)`; `IBuilderConfig` workspace → nothing (MIGraphX has no builder workspace); `IOptimizationProfile` → one program per batch size; `serialize`/`deserialize` → `migraphx::save`/`load` of `.mxr` under the same cache directory and fingerprint; `IExecutionContext::enqueueV3(stream)` → `program.run_async(params, hipStream)` with the device pointers from `DeviceBuffer`; `getTensorShape` → `program.get_parameter_shapes()`. Selected by `select()` on `//bazel:gpu_backend` in the same BUILD file; the CUDA build keeps `tensorrt_runner.cu` |
| Python engine | `inference/trt.py`, `trt_build.py` | `inference/ort_engine.py` with the `TRTEngine` interface on ONNX Runtime 1.29 + MIGraphX plugin EP | Validated API from Phase 0: `register_execution_provider_library`, `SessionOptions.add_provider_for_devices(gpu_devices, {"device_id", "migraphx_fp16_enable", "migraphx_exhaustive_tune"})`; `get_providers()` must list `MIGraphXExecutionProvider` after construction or the load **fails** (ORT falls back to CPU silently otherwise); compiled-program cache through the EP-context file (`ep.context_enable`, `ep.context_file_path`) in place of `.plan`, same fingerprint logic with suffix `.ctx.onnx`. `device_outputs=True` returns numpy; the callers already accept that. Patch the two `trt_processor.py` imports (upstream fork; offer upstream) |
| Model data assets | three Data assets with ONNX files, optional `.plan` bundle | unchanged | ONNX is vendor-neutral. FoundationPose and FoundationStereo ONNX come from NGC through Bazel `http_file` with `download_weights=True`; SAM 3 is exported by the user with `scripts/prepare_sam3_models.sh` after accepting the SAM licence (CPU export works). No `.plan` files are shipped |
| Service | `nvidia_pose_estimator_service.py`, `environment.py`, `model_warmup.py` | same files | `preload_tensorrt_libs` becomes a no-op list on AMD (ROCm libraries resolve through the image's `ld.so.conf`); `_clear_gpu_cache` already degrades; warmup stages stay to bound MIGraphX compile memory. The asset id `ai.intrinsic.nvidia_pose_estimator_service` and the `PoseEstimationService` contract are unchanged so OMTS's `perception_service_name` does not move |
| Image | `nvcr.io/nvidia/tensorrt` + `tensorrt_cu13_bindings`, `cuda-bindings` | `rocm/dev-ubuntu-24.04:10.2` (or the validated `python:3.12` + ROCm wheels set from the `amd-inference` venv: `onnxruntime==1.29`, `onnxruntime-ep-migraphx==1.0.0+rocm10.2.0`, `migraphx-libs`) + `libfoundation_pose_hip.so` | `select()` on `//bazel:gpu_backend` for base and pip set; the `build_full_image` flag pattern stays |
| Manifest | `nvidia.com/gpu` limit 1, persistent host volume for weights and plans | `amd.com/gpu` limit 1, same volume (now `.mxr` and EP-context files) | Configuration |

### 4.3 Memory and performance reality on the 8060S

- On NVIDIA the service wants 16 GB of GPU memory with hardware depth and
  24 GB with FoundationStereo loaded. On this machine `amd-smi` reports a
  96 GB VRAM carve-out (`TOTAL_VRAM: 98304 MB`) and `free` shows **31 GB of
  host RAM**: the BIOS gives the GPU most of the 128 GB. GPU memory is
  therefore not the constraint; **host memory during MIGraphX compilation
  is.** The FP32 box decoder compile with MLIR disabled grew past 20 GB and
  was OOM-killed; FP16 compiles of the same graphs stay well below that.
  Compile one model at a time (the warmup already stages) and keep FP16.
  On this machine, MIGraphX compiles must not run while a large Bazel build
  is running: the 32-way build plus one EP compile was enough to trigger
  the OOM killer again.
- FP16 compilation of all seven models is mandatory for both memory and
  speed. Validate FoundationPose scores against FP32 CPU results, since
  the reranking thresholds were tuned on TensorRT FP16 behaviour.
- The SAM 3 ViT-Huge encoder at 1008 by 1008 will be several times slower
  than on an A5000-class GPU. The exported graphs only accept 1008, so there
  is no cheap resolution knob. If the measured latency breaks the demo cycle
  time, the port includes re-exporting SAM 3 at a smaller resolution (the
  export script is in the repo); fewer detection calls per request is the
  first lever.
- Hypothesis count and refinement iterations (`n_hypotheses`, `n_refine`,
  `batch_size`) are already configurable and are the main latency levers on
  the FoundationPose side.
- Because the models dwarf everything else in the plan, the pose estimator
  should be treated as the memory budget owner: when it is enabled, the
  inference service and the HIP HDR path share what is left.

### 4.4 Sequencing inside this workstream

1. **Gate, standalone on the 8060S:** compile `refiner_net.onnx` (batch 42),
   `score_net.onnx` (batch 252) and the FoundationStereo ONNX with MIGraphX
   2.19 at FP16 from the `amd-inference` venv (`migraphx.parse_onnx`,
   `quantize_fp16`, `compile(gpu)`), then the four SAM 3 graphs once
   exported. Record unsupported operators, compile time, `.mxr` size, peak
   GTT/VRAM from `amd-smi`, and run time per batch. Script and results under
   `/mnt/models/opt/tests/pose_estimator_gate/`.
2. **Native library on HIP:** patch the external BUILD file to the repo's
   `cuda_library` macro; build `foundation_pose_cuda` with
   `--//bazel:gpu_backend=hip` and `=scale`; render the warmup cube at a
   fixed pose set with both and compare images (same test shape as 3.4).
3. **`migraphx_runner.cc`:** implement `IInferenceRunner`; link
   `libfoundation_pose_hip.so`; run the refine and score loop on the warmup
   cube through the existing C API (`fp_register_frame`) from Python.
4. **`ort_engine.py`:** SAM 3 and stereo processors on the MIGraphX EP; unit
   test against ONNX Runtime CPU on one captured frame.
5. **Image, manifest, warmup, cache:** build the AMD image, install the asset,
   `run_pose_estimation` against the simulated camera.

### 4.5 Demo-specific steps and acceptance (M3 of section 7)

- Build everything from the `AMD_acceleration` checkout: OMTS is deployed
  with `--override_module=intrinsic-core=/home/tgmeinde/GitHub/intrinsic-core
  --//bazel:gpu_backend=hip`, so the solution's existing
  `nvidia_pose_estimator_service_asset` target yields the AMD image and
  manifest without touching OMTS's BUILD.
- Model assets: the three public ONNX files through Bazel; SAM 3 exported by
  the user (`prepare_sam3_models.sh`, SAM licence on Hugging Face); the three
  `*_model_data_asset` bundles installed with `inctl asset install` exactly as
  OMTS's README section 4.1 describes.
- Register the estimator with `register_using_ioc_train_service` and verify
  with `run_pose_estimation` against `orbbec_camera` in `sim`: at least one
  detection of `ai.intrinsic.raw_stock_2x3x5`.
- Run `omts_app` with the unmodified `configs/omts/app_config.yaml`
  (`infeed_mode: "perception"`), `--num_cycles=3`.

**Acceptance:** three vision-guided cycles complete; `amd-smi` shows GPU
activity during detection and pose refinement; no pod in the cluster carries
a `nvidia.com/gpu` request; M2's capture repeated and tabulated against the
grid baseline.

### 4.6 Results so far (2026-11-25, 8060S, ROCm 10.2.0, MIGraphX 2.19)

Compile gate, `/mnt/models/opt/tests/pose_estimator_gate/gate.py`
(`results.jsonl`); errors are against ONNX Runtime CPU FP32 on the same
random inputs:

| Model, batch | Route | Compile | Program | Run | Max abs error | CPU FP32 run |
|---|---|---|---|---|---|---|
| refiner_net, 42 | MIGraphX FP32 | 64 s | 276 MB | 111 ms | 0 (bit-identical) | 580 ms |
| refiner_net, 42 | MIGraphX FP16 | 90 s | 138 MB | 34 ms | trans 5e-4, rot 1.1e-2 | |
| refiner_net, 42 | ORT MIGraphX EP FP16 | 90 s, 0.6 s from the EP-context cache | 138 MB | 32 ms | same as above | |
| score_net, 252 | MIGraphX FP32 | 259 s | 683 MB | 796 ms | 0 | 2221 ms |
| score_net, 252 | MIGraphX FP16 | 134 s | 342 MB | 151 ms | 0.055 on logits of range 36.6 | |
| foundation_stereo, 1x3x416x640 (dynamic export, 53,448 nodes) | MIGraphX | **fails** in `simplify_reshapes` (`add: Dimensions do not match`) | | | | 22.5 s |
| foundation_stereo static 416x640 (onnxsim, 8,351 nodes) | MIGraphX FP16 | fails in the same pass; **compiles with `MIGRAPHX_DISABLE_PASSES=simplify_reshapes`**: 2064 s | 2059 MB | 646 ms | disparity max 0.29 px, mean 0.038 px, range 32 px | |

FoundationStereo's TAO export is dynamic in height and width and carries
18k constants and 4.8k Shape nodes. The port adds a one-time static
re-export step (`onnxsim` at the service's stereo resolution; the 312
ScatterND index tensors make the file 2 GB, saved with external data) and
sets `MIGRAPHX_DISABLE_PASSES=simplify_reshapes` for this model, because
MIGraphX 2.19's reshape simplifier fails on it (dump kept for the upstream
report). The compile runs once per machine and lands in the cache.

SAM 3 (user's export, `gate_sam3.py`, FP16, random inputs; errors against
ONNX Runtime CPU FP32):

| Graph | MIGraphX API | ORT MIGraphX EP | CPU FP32 run | Max abs error (range) |
|---|---|---|---|---|
| text encoder (1x32 tokens) | 7 s compile, 5 ms | 10 s, 5 ms | 47 ms | 0.03 (4.3) |
| vision encoder (ViT-H, 1x3x1008x1008, 10,376 nodes) | 137 s compile, **274 ms** | see `results.jsonl` | 9.9 s | feat1 0.25 (6.4), feat0 0.003 (0.13), pos2 exact |
| mask decoder | fails: MLIR cannot legalize `tosa.reduce_max` in the fused attention | 110 s compile, **52 ms** | 515 ms | boxes 0.004 (0.84), masks 0.55 (18.0), mean 0.011 |
| box decoder (adds RoiAlign) | same MLIR failure; with `MIGRAPHX_DISABLE_MLIR=1` the `roialign_kernel` faults; FP32 and realistic prompt boxes fault too; a standalone RoiAlign with the identical operands runs correctly; a 60-node subgraph reproducer (synthetic weights, `/mnt/models/opt/tests/pose_estimator_gate/migraphx_roialign_repro/`) faults and runs only with `MIGRAPHX_DISABLE_PASSES=eliminate_contiguous,simplify_reshapes`, after which the full decoder faults in `concat_kernel` | compiles, then the same fault at run | 500 ms | **decision 2026-11-25: filed upstream as ROCm/AMDMIGraphX#5603 (inline reproducer with synthetic weights; related to #5126) and continue; text-prompted detection does not use it, only the box-prompt refinement pass** |

The pipeline's `OrtEngine` uses the ORT MIGraphX EP route, which handles the
attention fusion the MIGraphX API path rejects. Two MIGraphX 2.19 defects to
report upstream with reproducers: the `tosa.reduce_max` legalization in
`mlir.cpp:917` and the RoiAlign memory fault on `gfx1151`.

Native library on HIP (`fp_hip_smoke.py`, Python bindings, synthetic 5 cm
cube at 0.5 m, 252 hypotheses, 5 refinement iterations, FP16):

| Call | First call (includes MIGraphX compile) | Warm |
|---|---|---|
| `register()` | 228 s | **1.17 s** |
| `track()` | 67 s (compiles the batch-1 refiner) | **4 ms** (235 ms on the first call after a register) |

The estimated translation is (0.0002, 0.0019, 0.5002) m for a cube placed
at 0.5 m. Compiled programs land in the engine cache as
`refine_fp16_b42_160x160_<hash>.mxr` and `score_fp16_b252_...mxr`, so the
228 s is paid once per machine.

Open items in this workstream: the static FoundationStereo compile; SAM 3
(needs the user's Hugging Face export); the AMD image and manifest of the
service; a renderer-only differential test against the SCALE build.

## 5. Gazebo simulator rendering (workstream 4)

Gazebo renders simulated cameras with the Ogre-Next GL3+ engine in headless
mode (`server_main_impl.cc:317`). The image is already based on
`bullseye_mesa_with_zenoh`, and the manifest sets
`NVIDIA_DRIVER_CAPABILITIES=graphics,utility,compute` so the NVIDIA container
toolkit injects the vendor GL stack. On AMD nothing is injected; Mesa's
`radeonsi` driver inside the image renders through the `/dev/dri` render node
with EGL.

Work:

- Verify the `bullseye_mesa` package set contains `radeonsi` and
  `libdrm_amdgpu`; if it only ships `llvmpipe`, add the AMD Mesa driver
  packages. The existing TODO (`b/458481026`) mentions llvmpipe; software
  rendering is not acceptable for the port, the simulated cameras must render
  on the 8060S.
- Give the pod the render node and `render`/`video` groups per 1.2. The
  device plugin that handles `amd.com/gpu` mounts `/dev/dri/renderD*` for the
  allocated GPU; verify it also covers the card node if EGL needs it.
- Drop the NVIDIA env var in the AMD variant.
- Validate with a simulated camera capture and a frame-time comparison
  between `radeonsi` and `llvmpipe`.

This workstream has no code port; it is the cheapest proof that GPU
scheduling on the AMD cluster works and should go first in Phase 2.

## 6. Build, dependencies, and validation tooling (workstream 5)

### 6.1 Cleanup inventory

| Item | Today | Action |
|---|---|---|
| `.bazelrc:112-129` | `rules_cuda` flags, `sm_70` to `sm_89` | Add the `gpu_backend` setting and `--offload-arch` for HIP; keep CUDA flags for the NVIDIA configuration |
| `requirements.in` | `cuda-bindings`, `cuda-pathfinder`, `tensorrt-cu13-bindings`, `jax[cuda12]`, CUDA `torch` wheels | ROCm `torch` wheels in the AMD images; `tensorrt-cu13-bindings` and `cuda-bindings` become NVIDIA-only. `jax[cuda12]` and `tensorflow` have no importers in this repo; leave or drop |
| `MODULE.bazel` images | `tensorrt`, `tritonserver-onprem`, `tritonserver-ivm`, `torchserve-gpu`, `tensorflow-gpu` | Add ROCm bases; `torchserve-gpu` and `tensorflow-gpu` have no consumers in this repo |
| `intrinsic/production/external/nvidia_libs` | CUDA, cuDNN, NCCL redistributables for TensorFlow | No consumer in this repo; leave dormant |
| `intrinsic/production/external/nvidia_opengl` | `cc_opengl_test` macro setting `NVIDIA_DRIVER_CAPABILITIES` | Generalise to a vendor-neutral GL test macro once Gazebo runs on Mesa |
| `intrinsic_runtime/setup_nvidia.sh`, `uninstall_nvidia.sh`, `setup_k3s.sh` | NVIDIA-only | Add AMD counterparts per 1.2 |
| `renderutil.go` | Allowlist only | Resource mapping per 1.2 |

### 6.2 SCALE: compiling unmodified CUDA on the 8060S

SCALE (Spectral Compute) is a CUDA toolchain for AMD GPUs: an
`nvcc`-compatible compiler for nvcc-dialect CUDA including inline PTX, its own
CUDA runtime, driver, and math API implementation for AMD, and CUDA-X
wrappers over ROCm libraries. It impersonates a CUDA toolkit install.
`gfx1151` is a listed target, binaries live under `targets/gfx1151/bin/`, the
Free Edition licence permits commercial use, Thrust is in its nightly tests.
Managed-memory support on `gfx1151` was not confirmed in the docs reviewed;
the Phase 0 smoke test checks it. Allocation latency on `gfx1151` was poor in
1.7.2 and improved in 1.7.5.

Roles here:

- **Validation oracle (primary).** With no NVIDIA machine, SCALE is the only
  way to execute the CUDA sources as written: the perception kernels and the
  pose estimator's renderer and pipeline files. Their outputs become the
  golden files for the HIP builds. Treat them as CUDA semantics on this GPU,
  not NVIDIA bit patterns.
- **Alternative build path (evaluate).** `rules_cuda` pointed at SCALE's
  toolkit directory would build all CUDA sources for AMD without hipify. Kept
  as a measured alternative because the compiler is proprietary and the repo
  is open source; hipify-clang stays the integration path.

Not applicable to TensorRT (SCALE has no TensorRT) or to prebuilt
containers such as Triton.

```bash
export PATH=/opt/scale/targets/gfx1151/bin:$PATH   # shadows nvcc
nvcc -O3 -std=c++20 -arch=sm_86 -I ... -c <file>.cu.cc
```

### 6.3 Tests (none exist today; all must be created)

The repo has no tests for `intrinsic_inference/`, `intrinsic_perception/`, or
the pose estimator, and no image test data. Oracles that do exist:
`ComputeHdrMertensCpu` in `hdr_utils.cc`; OpenCV (`resize`, `GaussianBlur`,
`pyrDown`, `pyrUp`, `Laplacian`) for the lower-level kernels; the `minimal_model`
echo asset for the inference round trip; the pose estimator's debug artefact
dump and warmup cube for pose outputs.

To create:

1. Three-way differential tests for every public GPU function: SCALE-compiled
   CUDA, HIP build, OpenCV CPU, on synthetic inputs with per-dtype tolerances.
2. `hipify-clang --examine --print-stats-csv` in CI over both CUDA trees,
   failing on unsupported identifiers.
3. Unit tests for `ModelControllerBase` reconciliation,
   `ModelAssetsManagerLocalRepo`, and `_latest_versions`.
4. An OIP conformance test run against the CPU-only Triton image and the AMD
   backend; passing both defines "the proxy did not notice".
5. Pose estimator: MIGraphX versus CPU ORT numerical checks per model at FP16
   and FP32; renderer image diffs against SCALE; an end-to-end `sim` pose on
   a known object with a geometric tolerance.
6. Gazebo: simulated camera frame checksum and frame time under `radeonsi`
   and `llvmpipe`.

## 7. Demo: the OMTS digital twin on the AMD machine

The demo is the Open Machine Tending Solution (OMTS,
`github.com/intrinsic-ai/intrinsic-omts`): a UR5e loads a CNC vise with raw
stock, the machine "runs", the arm unloads and places the part back on the
infeed table, all in Gazebo. It replaces the earlier SO-101 placeholder as the
use case every workstream is measured against.

### 7.1 Findings from the checkout (2026-11-25)

- Cloned to `~/GitHub/intrinsic-omts` (HEAD `f897c36`, 2026-11-23). It pins
  `intrinsic-core` to `50927e35` = release `20261022.0`, an ancestor of this
  repository's `main`, and builds it from source through `git_override`.
- The cluster has k3s and Istio but **no Intrinsic Core deployment** (the
  gateway returns 404) and no `inctl`. Both come from the `20261022.0` GitHub
  release (`intrinsic-base-linux-amd64.tar`, `inctl-linux-amd64`).
- **Blind grid pick is only half wired upstream.** `GridInfeedStrategy` and
  `Tray` exist (`src/core/infeed.py`, `tray.py`) and `src/behaviors/pick.py`
  skips the camera and pose estimation when the mode is `grid`, picking at
  the static `root/pre_grasp` and `root/grasp` frames from
  `configs/omts/scene.updates.pbtxt`. But `src/main.py` raises
  `ValueError("Only 'perception' is currently supported")` for any other
  `vision.infeed_mode`, and no behaviour reads the tray slots. The unmodified
  application therefore always runs the vision-guided cycle, i.e. the pose
  estimator, which today is the NVIDIA-only service and is the subject of
  workstream 3 (section 4). Wiring the grid mode is a ten-line change in
  `main.py` (construct a `Tray` and `GridInfeedStrategy` when
  `infeed_mode == "grid"`), kept as a patch and offered upstream; it exists
  only so that M1 and M2 can run before the pose estimator port lands. The
  solution deployment itself stays unmodified.
- The deployment includes `nvidia_pose_estimator_service` with a
  `nvidia.com/gpu` limit; on this cluster that pod stays Pending until the
  AMD pose estimator (section 4, M3) replaces it in the solution's asset
  list. Nothing in the grid-mode cycle calls it. OMTS's `.bazelrc` also turns
  on the 5.8 GB TensorRT image and the weight download for it; both are
  command-line flags and are switched off for the M1 build only.
- `return_infeed` solves the place pose from the part pose saved at the pick;
  in grid mode that pose comes from the scene object spawned by the solution
  (`:raw_stock_2x3x5`) rather than from perception. To be verified in M1.
- Second Bazel workspace: `~/.bazelrc` already puts output bases on
  `/mnt/models/bazel` (40 GB used, 75 GB free). The OMTS build compiles
  Intrinsic Core again at the pinned commit; budget 30 to 40 GB.

### 7.2 Milestones

**M1: unmodified simulation running (blind grid, no GPU dependency).**

1. User: download the release artefacts (download rules block this agent):
   `gh release download --repo intrinsic-ai/intrinsic-core 20261022.0 --pattern intrinsic-base-linux-amd64.tar --output /mnt/models/opt/downloads/intrinsic-base-linux-amd64.tar --clobber`
   and the same for `inctl-linux-amd64` into `~/.local/bin/inctl`. (No
   container image pulls are needed from the user; all images come from
   Bazel.)
2. Deploy Intrinsic Core: `tar -C /mnt/models/opt -xf .../intrinsic-base-linux-amd64.tar && /mnt/models/opt/intrinsic-base`;
   wait for `app-intrinsic-base` pods; `curl localhost:17080/healthz`
   equivalent via `inctl doctor`.
3. Deploy the solution in simulation from the OMTS checkout, perception image
   kept light:
   `bazel run //:omts_solution -c opt --@intrinsic-core//intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator:build_full_image=False --@intrinsic-core//intrinsic_perception/intrinsic/perception/service/nvidia_pose_estimator:download_weights=False -- --address=localhost:17080 --operation_mode=sim`
4. Grid wiring (done, OMTS branch `AMD_acceleration`): `main.py` builds a
   `GridInfeedStrategy`; because the static `pre_grasp`/`grasp` frames of
   the scene are placeholders below the table (perception overwrites them),
   the grid path publishes them from the workpiece's pose in the belief
   world through the same frame calculator as the perception path (camera
   made optional). `app_config_grid.yaml` sets `infeed_mode: "grid"` and
   `return_shift: null`. Between runs, scene and Gazebo are reset with
   `tools/world:apply_scene_updates --reset_sim <deploy updates>`; grid mode
   trusts the belief world, which drifts from Gazebo after a cycle.
5. Run one cycle: `bazel run //src:omts_app -- --address=localhost:17080 --config=configs/omts/app_config_grid.yaml --num_cycles=1`
   and confirm the sequence pick, load vise, machining handshake, unload,
   place back, with `//tools/world:inspect_world` before and after.
6. Visual check: Gazebo GUI (`GZ_PARTITION=intrinsic_sim gz sim -g`) or RViz
   through `flowstate_ros_bridge`; see
   `developer_resources/learn/tutorials/visualize_the_robot.md`.

**Exit:** one full cycle completes in `sim` with `--num_cycles=1`, repeatable
three times in a row after `inctl solution stop` and redeploy.

**M2: capture a short run for AMD benchmarking.**

- `tools/capture_run.sh` (in the OMTS checkout, not in this repository): runs
  `omts_app --num_cycles=3` and samples, at 1 Hz, `amd-smi metric` (GPU busy,
  VRAM, power), host CPU from `/proc/stat`, and pod CPU and memory from
  `kubectl top`; records the Executive wall time per cycle and per behaviour
  subtree from `inctl logs` of the executive; keeps the Gazebo real-time
  factor from the simulator's stats topic. Output: one JSON lines file and a
  Markdown summary table per run under `/mnt/models/opt/runs/<timestamp>/`.
- Screen capture of the Gazebo window for the demo video (`gz sim -g` and the
  desktop recorder, or `ffmpeg -f x11grab`).
- Baseline is CPU-only (grid mode uses no GPU); it anchors every later
  comparison: HIP HDR path in the camera service, Gazebo rendering on
  `radeonsi`, pose estimator on MIGraphX.

**Branch note for M3.** OMTS HEAD targets Intrinsic Core at `50927e35`
(release 20261022.0); the `AMD_acceleration` branch is based on a newer
`main` (636 commits later) where `incode/motion_planning` and other labels
moved, so OMTS cannot build against it. Resolution (done 2026-11-25): the AMD
branch is squashed onto the pin as branch `AMD_acceleration-20261022`
(worktree `/mnt/models/opt/src/intrinsic-core-amd-20261022`, commit
`60a1275a`; two conflicts resolved, the perception pipeline keeps the
release's pin `4d79cf04` with the AMD patch). OMTS builds for M3 with
`--override_module=intrinsic-core=<that worktree> --@intrinsic-core//bazel:gpu_backend=hip`.

**M3: vision-guided mode on the AMD GPU.** This is the demo's end state,
not an option: the unmodified `app_config.yaml` (`infeed_mode: "perception"`)
runs with the simulated camera and every GPU stage on the 8060S. It needs
the pose estimator port of section 4 (FoundationPose, SAM 3, FoundationStereo
on MIGraphX plus the HIP renderer and pipeline) and the AMD inference asset
(2.2) for everything else that goes through the inference service. Section
4.5 lists the demo-specific steps and the acceptance test. M2's capture is
repeated for the before-and-after table.

## 8. Phases and acceptance criteria

### Phase 0: Environment, platform decisions, audits

- [x] Commit, APU, kernel, GPU target recorded; inventory of all NVIDIA GPU
      dependencies; inference service and perception kernel audits.
- [x] Distribution confirmed: Ubuntu 24.04.4 LTS.
- [x] Root filesystem relieved by moving everything large to `/mnt/models`
      (ROCm tree, k3s and service volumes via bind mounts, apt archives,
      caches, Bazel output root); root keeps about 16 GB free.
- [x] Purged ROCm 7.2.1; installed ROCm 10.2.0 (`amdrocm10.2` plus
      `amdrocm-core-dev10.2-gfx1151`); `rocminfo` lists `gfx1151`; `hipcc`,
      `hipify-clang`, `hipify-perl` present; HIP managed-memory smoke test
      passes with and without `HSA_XNACK`.
- [x] MIGraphX 2.19 and `onnxruntime-ep-migraphx` installed from AMD's pip
      indexes into `/mnt/models/venvs/amd-ort`; provider registers, lists the
      8060S, and runs a static-shape ONNX graph with CPU-matching results.
- [x] `torch==2.15.0+rocm10.2.0` with the `device-gfx1151` extras in
      `/mnt/models/venvs/amd-torch`: matmul, conv2d, and attention run on the
      8060S; FP16 34 TFLOPS, FP32 6.9 TFLOPS.
- [x] SCALE 1.7.5 installed from `pkgs.scale-lang.com` (EULA accepted by the
      user) into `/mnt/models/opt/scale` with its bundled ROCm 7.14.1 in
      `/mnt/models/opt/rocm-scale`; per-target toolchains under
      `/opt/scale/targets/<gfx>/bin/nvcc`.
- [x] SCALE smoke test passed 2026-11-25: unmodified CUDA (`cudaMallocManaged`
      plus kernel) compiled with `/opt/scale/targets/gfx1151/bin/nvcc` and ran
      correctly on the 8060S. Runtime needs `LD_LIBRARY_PATH=/opt/scale/targets/gfx1151/lib`;
      the package adds no `ld.so.conf` entry because libraries are per target.
- [x] **Option A validated 2026-11-25.** `squat/generic-device-plugin`
      DaemonSet advertising `amd.com/gpu` with 48 replicas on k3s; the node
      reports `amd.com/gpu: 48`. Two pods each requesting `amd.com/gpu: 1`
      ran torch FP16 matmuls on the 8060S concurrently (identical 20 s
      windows), 12.3 TFLOPS each, correct results. Manifests in
      `/mnt/models/opt/k8s/`. Inside a pod the nodes appear as `card0`
      (`root:video 0660`) and `renderD128` (`root:render 0660`); containers
      running as root work, non-root containers need the groups or a udev
      rule, as noted in 1.2.
- [ ] Deploy the AMD GPU DRA driver on a scratch k3s and test a shared
      `ResourceClaim` with two pods on the iGPU (option B); record whether
      `gfx1151` is enumerated.
- [ ] Decide the resource-name route (renderer mapping versus manifests).
- [ ] PREEMPT_RT kernel with `amdgpu` and ROCm user space on the IPC image.
- [x] **`hipify-clang --examine` over the perception GPU library, 2026-11-25:**
      all 25 files, **221 CUDA references converted, 0 unconverted**, no
      conversion warnings. Run from the Bazel execroot with the exact include
      and define flags of the `CudaCompile` action (via `bazel aquery`) plus
      `-I intrinsic_perception -I intrinsic_sdk`, against a CUDA 12.8.1 toolkit
      assembled from the `rules_cuda` components under
      `/mnt/models/opt/cuda-12.8.1-merged`. Two flags from Bazel's clang-21
      toolchain must be dropped for hipify's clang 24: the `cuda_wrappers`
      `-isystem` entry (otherwise libstdc++ errors) and the duplicate
      `-std=c++17`. Report: `/mnt/models/opt/tests/hipify_examine_report.txt`.
- [ ] `hipify-clang --examine` over the pose estimator's three CUDA files
      (needs the `foundation_pose_inference_library` external fetched).
- [x] **Kernel differential tests, 2026-11-25** (`cuda_image_proc:image_proc_test`):
      pixelwise, resize, Gaussian 5x5 (both borders, scale 1 and 4), PyrDown,
      PyrUp against exact host references; uint8 exact, float32 within
      1.8e-7; identical under HIP and SCALE. Exact references replaced the
      OpenCV ones planned in 3.4 for these kernels because their semantics
      are fully specified (decimation, zero-interleaving, truncating casts);
      OpenCV remains the reference for HDR fusion.
- [x] **HIP build path in Bazel, 2026-11-25.** `--//bazel:gpu_backend=hip`
      routes every `cuda_library` through `bazel/hip.bzl`: hipify-clang runs
      at build time on the untouched CUDA sources and headers (dependencies
      are built in CUDA mode through a configuration transition so the parser
      sees CUDA headers), `hipcc` compiles the result with the C++ toolchain's
      own compile flags obtained via `cc_common` (the repo's from-source
      libc++), and the hipified headers are exported under the original
      include paths. ROCm enters as the `@rocm` local repository. No file
      under `intrinsic_perception/` changed except the new test. Default CUDA
      configuration unaffected.
- [x] **First differential test passes on the 8060S**
      (`cuda_hdr:hdr_mertens_test`, GPU fusion vs OpenCV CPU): max abs error
      10 to 12 of 255, mean 0.09 to 0.31; 4.4 ms gray and 6.1 ms RGB at
      640x480, 29.9 ms RGB at 1920x1200 (77 Mpx/s). Initial tolerances
      (16 / 2.0 LSB) hold.
- [x] **SCALE backend in Bazel, 2026-11-25.** `--//bazel:gpu_backend=scale`
      compiles the untouched CUDA sources with SCALE's nvcc and links SCALE's
      CUDA runtime (`@scale`); same test binary. **Accuracy identical to HIP
      in all four cases** (max 11/12/3/10, mean 0.3138/0.0885/0.1463/0.1126 of
      255 against OpenCV), so the OpenCV gap is the algorithm and the HIP port
      is numerically faithful. **Performance: SCALE is 3 to 6x faster than HIP
      on the same GPU** (RGB 1920x1200: 10.6 ms vs 31.3 ms; gray 640x480:
      1.0 ms vs 4.4 ms; 17x13: 0.26 ms vs 1.5 ms). Root cause (rocprofv3):
      38 `hipMallocManaged` + 38 `hipFree` per call at 200/130 us, kernels at
      parity. **Fixed in the HIP build layer** with a link-time pooled
      allocator (`bazel/hip_shims/managed_pool.cc`); HIP now 10.8 ms vs
      SCALE 10.6 ms at 1920x1200, within 1.0 to 1.5x everywhere. No CUDA
      source changed.

**Exit:** two containers use the iGPU at the same time on k3s; all tool
chains installed; sharing and naming decisions written down.

### Phase 1: Standalone acceleration of every workload

- ONNX model via ORT 1.29 + MIGraphX plugin, `.mxr` persisted; CPU EP runs
  of small models to calibrate 2.4 thresholds; PyTorch policy on ROCm.
- Every GPU workload re-run under `HSA_CU_MASK` at 32, 24, and 16 CUs to
  measure how latency scales with the CU share (1.3).
- Perception kernels: SCALE golden capture, hipify-clang conversion, HIP
  build, HDR fusion on the 8060S, three-way comparison.
- Pose estimator gate: all seven ONNX models compiled by MIGraphX at FP16
  with operator coverage, compile time, `.mxr` size, and peak memory
  recorded; renderer and pipeline files compiled with SCALE and with HIP.
- Gazebo: `radeonsi` rendering from a plain container with the render node.

**Exit:** latency and memory tables for every workload; written go or no-go
for the pose estimator on 32 GB; HIP kernels within tolerance of SCALE and
OpenCV.

### Phase 2: Platform and the two cheap services

- `setup_amd.sh`, `uninstall_amd.sh`, `check_amd_support`, device plugin,
  renderer resource mapping.
- Gazebo on the AMD cluster in `sim` with simulated cameras.
- Camera service with the HIP `hdr_utils` and GPU access.

**Exit:** a `sim` solution with simulated cameras and software HDR runs on
the AMD cluster with no NVIDIA references in the rendered pods.

### Phase 3: Inference service

- OIP backend, controllers, protos, parsers, `inference_service_amd`
  manifest, CPU and GPU placement, OTel.

**Exit:** OIP conformance passes against Triton CPU and the AMD backend; a
skill calls one GPU-placed and one CPU-placed model end to end in `sim`.

### Phase 4: Pose estimator

- MIGraphX runner, hipified renderer and pipeline, Python processors on
  MIGraphX, ROCm image, cache, warmup, manifest.

**Exit:** `PoseEstimationService` returns poses within geometric tolerance on
a known object in `sim` on the AMD cluster; memory and latency documented;
`DEPTH_SOURCE_HARDWARE` and `DEPTH_SOURCE_STEREO` both exercised.

### Phase 5: Hardening and optimisation

- Concurrent Gazebo, inference, HDR, and pose estimator on one iGPU with the
  real-time control loop running; control jitter, bandwidth contention,
  thermal behaviour, memory headroom.
- `HSA_XNACK` on and off; remove per-kernel syncs; MIGraphX tuning on the
  hot models; FP16 everywhere accuracy allows.
- CU-mask experiments (1.3): pose estimator confined to 32 CUs with HDR on
  the remaining 8 versus unmasked time sharing; decide the production masks
  per service from capture-deadline misses, not from throughput alone.
- Restart with persisted caches; repeated model swaps; failure recovery.

**Exit:** benchmark report with commands, flags, limits, and the recommended
UMA carve-out.

## 9. Risks

1. **GPU sharing on Kubernetes.** The ROCm device plugin does not time-slice;
   four services request a GPU. The generic device plugin (option A) is
   expected to work but is a third-party component with no AMD backing; the
   AMD DRA driver (option B) has open issues about duplicate preparation and
   unconfirmed iGPU enumeration. Phase 0 proves A and measures B.
2. **Pose estimator memory.** 16 to 24 GB of NVIDIA GPU memory versus 32 GB
   total unified memory. FP16 and a large UMA carve-out may not be enough;
   the Phase 1 gate exists to find out early.
3. **MIGraphX operator coverage** on SAM 3 and FoundationStereo graphs, and
   its weakness on dynamic shapes; FoundationStereo is exported as "dynamic".
4. **PREEMPT_RT kernel compatibility** of `amdgpu` and ROCm user space.
5. **Shared APU resources**: CPU inference, GPU inference, rendering, and
   real-time control on one memory bus and thermal budget.
6. **ROCm on consumer iGPUs is newly official**; wheel provenance matters;
   bf16 bugs reported; MIGraphX plugin EP is a recent packaging change.
7. **Bazel HIP toolchain** has no standard rule set; hermetic ROCm fetch and
   hipify-clang as a build action with the full include closure need early
   prototyping.
8. **Two upstream repositories** (`foundation-pose-inference-library`,
   `foundationpose_perception_pipeline`) need AMD forks or branches and a
   path to merge back.
9. **SCALE as the only CUDA oracle**: proprietary, its own math libraries,
   managed memory unverified on `gfx1151`.
10. **Ephemeral `/models` cache** in the inference service; MIGraphX compile
    times make a persistent volume or shipped `.mxr` artefacts necessary.

## 10. Recommended next action

Milestone M1 of the demo (7.2): deploy Intrinsic Core `20261022.0` on the
existing k3s, deploy `//:omts_solution` in `sim` with the light perception
image, wire the grid infeed in `src/main.py`, and run one machine tending
cycle. In parallel, finish the inference service's ROCm 10.2 layer (2.5).
Everything else in Phases 2 to 5 is measured against M2's capture.

## References

- Intrinsic Core inference module: https://github.com/intrinsic-ai/intrinsic-core/tree/main/intrinsic_inference
- FoundationPose inference library (Intrinsic fork): https://github.com/intrinsic-opensource/foundation-pose-inference-library
- FoundationPose perception pipeline (Intrinsic): https://github.com/intrinsic-opensource/foundationpose_perception_pipeline
- ROCm 10.2.0 release notes and support matrix: https://rocm.docs.amd.com/en/latest/about/release-notes.html
- Install AMD ROCm 10.2.0 (apt, amdgpu-install, pip, runfile): https://rocm.docs.amd.com/en/latest/install/rocm.html
- Install MIGraphX via pip (ROCm 10): https://rocm.docs.amd.com/projects/ai-ecosystem/en/latest/inference/migraphx.html
- Install ONNX Runtime MIGraphX plugin EP via pip (ROCm 10): https://rocm.docs.amd.com/projects/ai-ecosystem/en/latest/inference/onnxruntime.html
- AMD GPU specifications (gfx1151): https://rocm.docs.amd.com/en/latest/reference/gpu-specs.html
- ROCm Kubernetes device plugin: https://github.com/ROCm/k8s-device-plugin
- ROCm device plugin, "Can multiple containers share the same GPU?" (open): https://github.com/ROCm/k8s-device-plugin/issues/143
- AMD GPU DRA driver: https://github.com/ROCm/k8s-gpu-dra-driver
- AMD GPU DRA driver, whole-GPU sharing via consumable capacity (proposal): https://github.com/ROCm/k8s-gpu-dra-driver/issues/127
- AMD GPU DRA driver, Ryzen AI iGPU and NPU discussion: https://github.com/ROCm/k8s-gpu-dra-driver/issues/141
- AMD GPU DRA driver, field report on Radeon AI PRO R9700 incl. shared claims: https://github.com/ROCm/k8s-gpu-dra-driver/issues/135
- AMD GPU DRA driver blog: https://rocm.blogs.amd.com/software-tools-optimization/dra-gpu/README.html
- Generic device plugin: https://github.com/squat/generic-device-plugin
- HAMi AMD device plugin (fractional sharing): https://github.com/Project-HAMi/amd-device-plugin
- HAMi AMD sharing, how it works: https://project-hami.io/docs/userguide/amd-device/how-it-works
- NVIDIA time-slicing reference behaviour: https://docs.nvidia.com/datacenter/cloud-native/gpu-operator/latest/gpu-sharing.html
- ROCm: setting the number of compute units (`HSA_CU_MASK`, `ROC_GLOBAL_CU_MASK`, WGP rule): https://rocm.docs.amd.com/en/latest/how-to/setting-cus.html
- ROCm environment variables reference: https://rocm.docs.amd.com/en/latest/reference/env-variables.html
- HIP stream management (`hipExtStreamCreateWithCUMask`): https://rocm.docs.amd.com/projects/HIP/en/develop/doxygen/html/group___stream.html
- AMD ROCm 10.2 PyTorch wheels (repo.radeon.com): https://repo.radeon.com/rocm/manylinux/
- TheRock gfx1151 history (pre-10.2 workaround, not used): https://github.com/ROCm/TheRock/discussions/655
- Strix Halo bf16 and attention findings: https://github.com/ROCm/ROCm/issues/6034
- rocm/pytorch Docker image: https://hub.docker.com/r/rocm/pytorch
- ONNX Runtime ROCm EP (removed in 1.23): https://onnxruntime.ai/docs/execution-providers/ROCm-ExecutionProvider.html
- ONNX Runtime MIGraphX EP: https://github.com/microsoft/onnxruntime/blob/gh-pages/docs/execution-providers/MIGraphX-ExecutionProvider.md
- MIGraphX plugin EP on gfx1151 report: https://github.com/royshil/obs-backgroundremoval/pull/1015
- Plugin-EP registration API notes: https://github.com/JustinTArthur/libchromadec/issues/23
- AMD MIGraphX: https://github.com/ROCm/AMDMIGraphX
- Triton on ROCm (AMD fork, hipified core): https://github.com/ROCm/triton-inference-server-core
- Triton ROCm fork README: https://github.com/ROCm/triton-inference-server-server/blob/rocm7.2_r25.12/README.md
- HIPIFY documentation: https://rocm.docs.amd.com/projects/HIPIFY/en/latest/
- hipify-clang usage: https://rocm.docs.amd.com/projects/HIPIFY/en/latest/how-to/hipify-clang.html
- HIP porting guide: https://rocm.docs.amd.com/projects/HIP/en/latest/how-to/hip_porting_guide.html
- HIP unified memory and XNACK: https://rocm.docs.amd.com/projects/HIP/en/latest/how-to/hip_runtime_api/memory_management/unified_memory.html
- ROCm compiler reference: https://rocm.docs.amd.com/projects/llvm-project/en/latest/reference/rocmcc.html
- `rocm_library` in rules_ml_toolchain: https://github.com/openxla/xla/pull/49794
- rules_ll CUDA and HIP: https://ll.eomii.org/guides/cuda_and_hip/
- bazel-contrib/rules_cuda: https://bazel-contrib.github.io/rules_cuda/latest/
- SCALE documentation: https://docs.scale-lang.com/stable/
- SCALE product page: https://scale-lang.com/
- SCALE on gfx1151 allocation latency: https://github.com/spectral-compute/scale-validation/issues/89
- Cross-Vendor GPU Programming: Extending CUDA Beyond NVIDIA: https://dl.acm.org/doi/10.1145/3723851.3723860
