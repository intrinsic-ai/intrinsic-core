# Intrinsic Core on AMD Ryzen AI: XDNA 2 NPU Backend (Deferred)

Date: 2026-11-24

Status: **Deferred.** This work was split out of
`intrinsic_inference_amd_ryzen_ai_porting_plan.md` on 2026-11-24. The main
plan delivers iGPU and CPU acceleration first. This document preserves the
NPU findings and the integration path so the work can resume without
re-research. Nothing here has been built or tested.

## Why deferred

- No AMD Kubernetes device plugin exists for the XDNA NPU; exposing
  `/dev/accel/accel0` on k3s needs a generic device plugin or a CDI spec plus
  pod security settings, and a renderer allowlist change. This is the single
  largest blocker and is independent of the iGPU work.
- The Ryzen AI Linux SDK has its own constraints (Ubuntu 24.04, Python 3.12,
  64 GB RAM recommended) that the iGPU path does not have.
- The NPU only runs INT8/BF16 ONNX models; policies such as SmolVLA stay on
  the iGPU regardless. The incremental win is a few small vision models,
  which the main plan serves on the iGPU or CPU in the meantime.

## Hardware and software facts (development machine, 2026-11-24)

| Item | Value |
|---|---|
| NPU | XDNA 2, PCI `1022:17f0` (Strix Halo), `amdxdna` kernel module loaded |
| Device node | `/dev/accel/accel0`, owner `root:render`, mode `0666` |
| Kernel | `7.0.0-43-generic` (in-tree `amdxdna` requires `>= 6.10`) |
| Missing | XRT 2.26 user space, Ryzen AI Software 1.9 runtime, Python 3.12 venv |
| RAM | 32 GB (AMD recommends 64 GB for the SDK) |

## AMD software status (November 2026)

- Ryzen AI Software 1.9.0 provides an **NPU-only Linux flow** for Strix Point,
  Krackan Point, and Strix Halo. Phoenix and Hawk Point (XDNA 1) are not
  supported on Linux. The iGPU execution provider in the Ryzen AI SDK is
  Windows-only; on Linux the iGPU goes through ROCm (main plan).
- Requirements: Ubuntu 24.04 LTS, kernel >= 6.10, Python 3.12, XRT packages
  `xrt_202620.2.26.89` and the `xrt_plugin ... amdxdna` driver package.
  Verify with `source /opt/xilinx/xrt/setup.sh && xrt-smi examine`.
- Inference runs through ONNX Runtime with `VitisAIExecutionProvider`. The
  EP partitions the graph; supported subgraphs run on the NPU, the rest on
  CPU, **silently**. Supported precisions are INT8 and BF16; FP32 is
  auto-cast to BF16. Quantize with AMD Quark. Models with ONNX opset 17 are
  recommended. First load compiles the model; the result can be saved as an
  ORT EP-context model or in the Vitis AI cache directory.
- Known issues: NaN or wrong outputs for some multi-output graphs under the
  Vitis AI EP (AMD issue tracker); firmware and driver version coupling;
  in-tree `amdxdna` on older kernels lacking ioctls the shim needs.
- No Triton build anywhere includes the Vitis AI provider, so the NPU can
  only be served by a custom ONNX Runtime process.
- An open-source alternative EP for XDNA 2 exists (IRON/MLIR-AIE based) but
  covers only matrix-multiply operators; not production grade.

## Container access recipe (from community images, to be verified)

```
--device /dev/accel/accel0 --device /dev/dri \
--group-add "$(getent group render | cut -d: -f3)" \
--cap-add IPC_LOCK --ulimit memlock=-1
```

Failure modes that each look like "no NPU found": missing `render` group,
missing `IPC_LOCK` or memlock limit (first buffer mmap fails with `EAGAIN`),
missing NPU firmware in `/lib/firmware/amdnpu/`. Privileged mode is not
needed. XRT user space lives in the image; the kernel driver stays on the
host.

## Kubernetes exposure options (k3s)

1. CDI spec mapping `/dev/accel/accel0`, consumed by containerd, with a
   generic CDI-aware device plugin.
2. Generic device plugin (`squat/generic-device-plugin` or
   `smarter-device-manager`) advertising a custom resource such as
   `amd.com/npu`.
3. Fork Intel's NPU device plugin, which already handles `/dev/accel/accelN`,
   to match PCI vendor `1022` and device `0x17f0`.

In all cases the pod needs `IPC_LOCK`, a `supplementalGroups` entry for the
render GID, and an unlimited memlock ulimit via the runtime's default
ulimits. `intrinsic/assets/deploy/renderutil.go:194` must allowlist the chosen
resource name, and the `intrinsic_service` manifest proto must be checked for
capability and group fields.

## Integration path into the main plan's design

The main plan was shaped so this is additive:

- **Service asset:** add `ai.intrinsic.inference_service_amd_npu`, a sibling
  of `inference_service_amd`, reusing the proxy image with a Ubuntu 24.04 +
  XRT + Ryzen AI 1.9 backend image (Python 3.12 venv inside the image).
- **Model config:** `OnnxRuntimeModelConfig` already carries a provider list
  with per-provider options. An NPU model lists
  `VitisAIExecutionProvider` first (options: `config_file`, `cache_dir`,
  EP-context flag) and `CPUExecutionProvider` second.
- **Backend:** the same `amd_inference_server` OIP implementation, started
  with the Vitis AI wheel instead of the MIGraphX plugin. The per-node EP
  assignment check from the main plan becomes the "no silent full-CPU
  fallback" gate here.
- **Compile cache:** same persistent-volume or ship-the-artifact requirement,
  using EP-context ONNX files.
- **Controller:** `model_controller_onnxruntime.py` unchanged.

## Phases when resumed

1. Install XRT and Ryzen AI 1.9 on the dev machine; `xrt-smi examine` lists
   the NPU; run AMD's ResNet INT8 getting-started sample.
2. Quantize one representative detector with Quark, export an EP-context
   model, verify the partition report and numerical parity against the
   FP32 CPU result.
3. Container enumeration with the minimal device flags above; then k3s
   exposure via one of the three options; renderer allowlist change.
4. New service asset; end-to-end skill call in `sim`.
5. Concurrent NPU + iGPU + CPU load test on the shared memory bus.

## Robotics use (SO-101)

NPU for a compact INT8 detector or segmentation head whose outputs feed the
behavior tree or the policy inputs. It does not accelerate a policy that
consumes raw camera frames; that stays on the iGPU.

## References

- Ryzen AI Software 1.9.0 docs: https://ryzenai.docs.amd.com/en/latest/index.html
- Ryzen AI Linux installation: https://ryzenai.docs.amd.com/en/latest/linux.html
- Ryzen AI model deployment and EP context cache: https://ryzenai.docs.amd.com/en/latest/modelrun.html
- Vitis AI Execution Provider: https://onnxruntime.ai/docs/execution-providers/Vitis-AI-ExecutionProvider.html
- AMD xdna-driver (amdxdna, XRT shim): https://github.com/amd/xdna-driver
- Open-source ONNX Runtime EP for XDNA 2, RyzenAI-SW issue 356: https://github.com/amd/RyzenAI-SW/issues/356
- Rootless container with Ryzen AI 1.9 (device flags): https://github.com/PjSalty/linux-ryzen-ai-npu
- Whisper on XDNA, container device flags: https://github.com/drakosha/whisper-xdna
- XDNA 2 on Arch Linux stack notes: https://github.com/craigchandler/ryzen-ai-arch
- ZimaOS hands-on with the Strix Halo NPU: https://www.zimaspace.com/docs/hardware/amd-ryzen-ai-npu-on-zimaos
- Intel NPU device plugin (reference design for `/dev/accel`): https://github.com/intel/intel-device-plugins-for-kubernetes/blob/main/cmd/npu_plugin/README.md
