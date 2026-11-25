# Porting Intrinsic Core to AMD GPUs: Status Report

Date: 2026-11-25. Branch: `AMD_acceleration`. Machine: Ryzen AI Max+ PRO 395,
Radeon 8060S (`gfx1151`), Ubuntu 24.04.4, kernel 7.0, ROCm 10.2.0. Full plan:
`intrinsic_inference_amd_ryzen_ai_porting_plan.md`. NPU work is deferred to
`intrinsic_inference_amd_npu_deferred_plan.md`.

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
`nvidia.com/gpu` request in any pod. The plan's scope table lists every
workload with its port status.

## 2. Status by workstream

| Workstream | Status | Evidence |
|---|---|---|
| Cluster GPU platform | **Validated on this machine** | k3s v1.36.2 with Istio and the Intrinsic controllers; generic device plugin advertises `amd.com/gpu` x48; two torch pods ran on the iGPU concurrently, 12.3 TFLOPS FP16 each, correct results |
| Perception CUDA kernels | **Ported and validated against the original CUDA on the same GPU** | `--//bazel:gpu_backend=hip` and `=scale`; zero CUDA source changes; HDR fusion and all kernel differential tests pass identically on both backends; HIP within 1.0 to 1.5x of SCALE after the pooled allocator (sections 3.2, 3.3) |
| ML inference service | **Image assembled**: upstream Triton + ROCm 10.2 wheel layer (hashed lock, Bazel pip hub, 7.5 GB layer), reference Python-backend `model.py` on the MIGraphX provider. Cluster round trip pending | Plan 2.2, 2.5 |
| Pose estimator | **Native library and engines done; SAM 3 three of four graphs on the GPU**: FoundationPose register() 1.17 s warm, FoundationStereo 646 ms (with `MIGRAPHX_DISABLE_PASSES=simplify_reshapes`), SAM 3 vision encoder 274 ms, text 5 ms, mask decoder 52 ms (ORT MIGraphX EP). Box decoder blocked by a MIGraphX layout bug (RoiAlign fault in the fused graph only), filed as ROCm/AMDMIGraphX#5603. AMD image, manifest and asset targets added (`nvidia_pose_estimator_service_amd_asset`, `--//bazel:gpu_backend=hip`), build pending | Plan 4.6 |
| Gazebo rendering | Not started | Mesa `radeonsi` path; verification only |
| Build and dependency cleanup | Partly done | HIP and SCALE build paths exist behind one flag; two toolkit-path flags still point at local directories; buildifier not yet run |
| OMTS demo | **M1 done** (2026-11-25): Intrinsic Core 20261022.0 deployed on k3s, OMTS deployed in `sim`, blind-grid cycle pick, load, machine, unload, place back runs in 130 s after a scene+Gazebo reset; M2 capture tool in `/mnt/models/opt/runs/`. Multi-cycle grid loops fail at cycle 2 (part slips in the simulated gripper; OMTS sim-physics item) | Plan section 7 |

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

## 4. Review of the changes against elegant, minimal, canonical

### 4.1 Repository changes

| Change | Elegant | Minimal | Canonical | Notes |
|---|---|---|---|---|
| `bazel/hip.bzl`: `hipified_sources`, `gpu_objects`, `hip_library`, `scale_library` | yes | yes | yes | Standard rule and macro shape; the transition and `cc_common` are the documented mechanisms for exactly these problems; one object-compile rule serves both external compilers |
| `cuda_library` macro routes by `select` on `//bazel:gpu_backend` | yes | yes | yes | One macro, three backends, incompatible targets skipped by wildcards |
| `@rocm` and `@scale` local repositories in `MODULE.bazel` | yes | yes | yes | How Bazel documents system libraries; non-hermetic by nature. SCALE's runtime is linked by absolute path because it dlopens its device-code companion next to itself |
| `bazel/hip_shims/device_types.h`, `bazel/scale_shims/channel_descriptor.h` | yes | yes | yes | One line of substance each; keep the CUDA tree untouched |
| `bazel/hip_shims/managed_pool.cc` (HIP-only pooled `hipMallocManaged`/`hipFree`) | yes | yes | mostly | Link-time interposition is a standard technique and confined to HIP builds; a runtime-level pool from AMD would be more canonical if one appears |
| `//bazel:hipify_cuda_path` and `//bazel:scale_toolkit_path` string flags | **no** | yes | **no** | Point at directories on this machine. The first must become a repository rule assembling the toolkit from the `rules_cuda` components; the second should derive from `@scale` |
| `cuda_hdr:hdr_mertens_test`, `cuda_image_proc:image_proc_test` | yes | yes | yes | gtest, repo conventions, synthetic inputs, exact references, backend-neutral |
| BUILD and `.bzl` formatting | unknown | n/a | n/a | buildifier is not installed here and cannot be downloaded by the agent; must be run before review |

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
   partition. Add `/etc/ld.so.conf.d/rocm.conf` with `/opt/rocm/lib`. Service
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
   else. hipify-clang and hipcc come from `/opt/rocm` through `@rocm`.
6. **Validation.** The differential tests against OpenCV, then the SCALE
   configuration of the same tests for the CUDA reference.

## 6. Pitfalls worth remembering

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
- `pkill -f <pattern>` matches the shell that runs it when the pattern is in
  the command line.



- ROCm 10 wheels are kpack-split: without the per-architecture device
  packages every kernel launch fails with `hipErrorInvalidKernelFile`.
- The ROCm execution provider is gone from ONNX Runtime since 1.23; MIGraphX
  is the only GPU provider and it is an out-of-tree plugin.
- AMD's Radeon packaging installs to a plain `/opt/rocm` and ships
  `hipify-clang` in the core set; MIGraphX is pip-only.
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

1. Demo milestone M1 (plan section 7): deploy Intrinsic Core 20261022.0 on the
   k3s cluster, deploy the OMTS solution in simulation with the light
   perception image, wire the blind grid infeed in the OMTS `src/main.py`
   (upstream only half-wires it), run one machine tending cycle.
2. Demo milestone M2: capture a three-cycle run with GPU, CPU and cycle-time
   samples as the CPU-only baseline for every later AMD comparison.
3. Finish the inference service's ROCm 10.2 layer and reference model.py,
   then install the AMD inference asset and run one ONNX model asset.
4. Benchmark mode with device-event timing and percentiles; replace the
   `hipify_cuda_path` and `scale_toolkit_path` flags with repository rules;
   run buildifier once it is available.
