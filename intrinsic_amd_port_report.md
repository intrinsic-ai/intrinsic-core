# Intrinsic Core on AMD Ryzen AI

Port status, 27 November 2026. Workstation: Ryzen AI Max+ PRO 395, Radeon 8060S iGPU, ROCm 10.2.

**Where it stands:** the machine-tending digital twin runs a full vision-guided cycle in simulation. The camera image is analysed by SAM 3 and FoundationPose on the AMD iGPU, and the robot, a Universal Robots UR5e, picks the part where the models found it, loads the CNC, unloads, and places the part back. Everything else runs on the CPU. The NPU is not used. The Triton inference service, which this demo does not need, was tested separately on the iGPU. A regression suite re-runs all of these checks with one command; all ten pass. One caveat about the simulation itself: the cycle completes in the belief world, but in Gazebo's physics the part does not stay in the vise (see [Open points](#open-points)).

## The cell

| Part | What it is |
|---|---|
| Robot | **Universal Robots UR5e**, a 6-axis collaborative arm |
| Gripper | Robotiq Hand-E |
| Camera | Orbbec Gemini depth camera, mounted on the wrist |
| Machine | CNC enclosure with a Schunk vise |
| Workpiece | Raw stock block, 2 x 3 x 5 inches |

All of it is simulated in Gazebo; this is the default cell of the Open Machine Tending Solution (OMTS).

## What runs where

| CPU (in use) | iGPU (in use) | NPU (not used) |
|---|---|---|
| Kubernetes cluster and Intrinsic Core services | SAM 3 vision encoder, text encoder, mask decoder | Nothing runs on the NPU |
| Behavior Tree executive, motion planning, robot control | FoundationPose refiner and scorer | Deferred to a separate plan |
| Gazebo physics | FoundationPose renderer and image pipeline (HIP) | The device and the Ryzen AI SDK are present on the machine |
| SAM 3 box decoder (one model, upstream MIGraphX bug) | Gazebo camera rendering (Mesa 25 radeonsi) | |
| | Models served by the inference service, when it is installed | |
| | FoundationStereo (PyTorch, FP16), when the pose estimator is built with that option and stereo depth is selected | |
| About 24 % busy on average during a cycle | 7 % busy on average over a cycle, up to 99 % while detecting | |

## Step by step through one cycle

| Step | Runs on | Note |
|---|---|---|
| Simulate the cell (physics) | **CPU** | |
| Render the wrist camera image | **iGPU** | New simulator image with Mesa 25; the stock image's driver predates this chip. The simulator's manifest requests the GPU and the platform attaches it. |
| Find the part in the image (SAM 3) | **iGPU** | 0.3 s. With the same models on the CPU: 8.0 s. |
| Refine detections from box prompts (SAM 3 box decoder) | **CPU** | About 1 s per candidate. Stays on the CPU until [ROCm/AMDMIGraphX#5603](https://github.com/ROCm/AMDMIGraphX/issues/5603) is fixed. |
| Estimate the part's 6-DoF pose (FoundationPose) | **iGPU** | About 1.5 s per candidate and pass, two passes per detection, at FP16. |
| Plan and execute pick, load, unload, place | **CPU** | Motion planning and real-time control. |

One detection takes 12 to 18 s in total; one full vision-guided cycle 147 to 165 s over four runs. The blind-grid cycle without perception takes about 133 s.

## What was changed to migrate to AMD

The port swaps the GPU backend underneath the application. No CUDA source file, skill, behaviour or interface was edited, and the NVIDIA build stays the default. One build flag selects the AMD path: `--//bazel:gpu_backend=hip`.

| Layer | On NVIDIA | On AMD | What was changed |
|---|---|---|---|
| GPU kernels (image processing, HDR) | CUDA, compiled by nvcc | HIP, compiled by ROCm's hipcc | Build rules only. The existing `cuda_library` macro converts the untouched CUDA sources with hipify-clang at build time. A pooled allocator, linked in for HIP builds, closes a runtime gap. Two new tests compare results with the CPU and with the original CUDA. |
| FoundationPose engines (refiner, scorer) | TensorRT | MIGraphX, FP16 | A second inference runner next to the TensorRT one, added as a patch on the external library and chosen at build time. Compiled programs are cached per batch size. |
| FoundationPose renderer and image pipeline | CUDA | HIP | Nothing in the sources; they go through the same build-time conversion as the kernels. |
| SAM 3 | TensorRT engines | ONNX Runtime with the MIGraphX execution provider, FP16 | One engine class with the same interface as the TensorRT one, added as a patch on the perception pipeline and selected by an environment variable in the image. The box decoder is pinned to the CPU provider. |
| FoundationStereo (optional) | TensorRT engine from NVIDIA's ONNX export | PyTorch ROCm 10.2, FP16, from NVIDIA's PyTorch checkpoint of the same model | The ONNX export does not compile in MIGraphX 2.19. One build flag (`foundationstereo_pytorch=True`) adds PyTorch ROCm (2.9 GB) and NVIDIA's TAO model code to the image and selects a data asset with the checkpoint; a PyTorch engine in the same pipeline patch is used when that checkpoint is present. No service code changed; without the flag nothing changes. |
| Pose estimator image | CUDA and TensorRT base image | Plain Python base plus a ROCm 10.2 layer | A sibling image, manifest and asset target. The ROCm layer is built from AMD's Python wheels with a hashed lock file. The manifest asks for `amd.com/gpu`. |
| Simulator image (Gazebo) | Debian bullseye Mesa, NVIDIA driver from the host; GPU optional, so a local cluster runs it in software | Debian trixie Mesa 25 with the AMD driver, plus the ROCm runtime; GPU required | A second base image selected by the same flag, and a manifest that requires `amd.com/gpu`. |
| Cluster | NVIDIA device plugin, `nvidia.com/gpu` | Generic device plugin, `amd.com/gpu` shared by several pods | A device plugin on the k3s node, three helper scripts for a single workstation (disk thresholds, image garbage collection, recovery) and the regression suite. |
| Inference service | Triton with NVIDIA backends | Triton with a ROCm 10.2 layer and the MIGraphX provider | Image and asset targets, a reference model script, and test models with a client. Tested on the iGPU; the demo does not use it. |

**In numbers:** 64 files in the intrinsic-core fork, with more than half of the added lines in four dependency lock files; the only files touched under the perception sources are the two new tests. The OMTS fork changes 11 files: the blind-grid mode, a benchmark capture script and the headless video tools.

**Not code, but different from upstream:** the workpiece estimator is registered with the prompt "block" and threshold 0.5 (see [Deviations](#deviations-from-the-upstream-demo)).

## Videos

| Recording | Real time | Time-lapse |
|---|---|---|
| Vision-guided cycle, models on the iGPU | [123 s](https://github.com/ThomasGmeinder/intrinsic-omts/blob/AMD_acceleration/docs/omts_vision_cycle_amd_igpu.mp4) | [5x, 25 s](https://github.com/ThomasGmeinder/intrinsic-omts/blob/AMD_acceleration/docs/omts_vision_cycle_amd_igpu_5x.mp4) |
| Blind-grid cycle, CPU only | [141 s](https://github.com/ThomasGmeinder/intrinsic-omts/blob/AMD_acceleration/docs/omts_cycle_amd_workstation.mp4) | [5x, 28 s](https://github.com/ThomasGmeinder/intrinsic-omts/blob/AMD_acceleration/docs/omts_cycle_amd_workstation_5x.mp4) |

The vision-guided recording was made before the FP16 fix, when pose estimation took 41 s; that wait is trimmed. A recording of the faster cycle exists on the workstation and is not published yet.

## Code

| Fork | Branch | Contents |
|---|---|---|
| [intrinsic-core](https://github.com/ThomasGmeinder/intrinsic-core/tree/AMD_acceleration) | `AMD_acceleration` (on release 20261022.0) | The port itself: build support for the AMD GPU, the pose estimator on MIGraphX, cluster helpers. [Porting notes](PORTING_TO_AMD.md) |
| [intrinsic-omts](https://github.com/ThomasGmeinder/intrinsic-omts/tree/AMD_acceleration) | `AMD_acceleration` | The demo: blind grid pick mode, benchmark capture, headless video recording. |

## Models on the iGPU, measured standalone

FP16 through MIGraphX, against the same model on the CPU, unless the row says otherwise.

| Model | iGPU | CPU | Speed-up |
|---|---:|---:|---:|
| FoundationPose refiner | 34 ms | 580 ms | 17x |
| FoundationPose scorer | 151 ms | 2.2 s | 15x |
| FoundationStereo, statically simplified ONNX export through MIGraphX (34-minute compile; not what the service uses) | 646 ms | 22.5 s | 35x |
| FoundationStereo, NVIDIA's commercial checkpoint in PyTorch, 736x320 (what the service option uses) | 0.97 s | not measured | |
| SAM 3 vision encoder | 274 ms | 9.9 s | 36x |
| SAM 3 text encoder | 5 ms | 47 ms | 9x |
| SAM 3 mask decoder | 52 ms | 515 ms | 10x |
| SAM 3 box decoder | on the CPU (see above) | | |

FoundationStereo in PyTorch, one stereo pair at 736x320 with 22 refinement iterations:

| Variant | Time per stereo pair | Note |
|---|---:|---|
| FP32 | 2.87 s | baseline |
| FP16 (autocast) | 0.97 s | what the service uses |
| FP16 + convolution algorithm search | 0.97 s | no gain; MIOpen's default choice is already the fastest |
| FP16 + `torch.compile` | 0.83 s | 235 s compile on first start; available through `FP_STEREO_TORCH_COMPILE`, off by default |
| FP16, 8 iterations instead of 22 | 0.75 s | changes the model's refinement depth |

The recovered disparity is the same in every variant (see the milestone below). The first inference at a new image size peaks at 14 to 16 GB of GPU memory while MIOpen selects convolution algorithms; the image keeps that selection on the models volume, after which the peak is 1.5 GB.

## Inference service (Triton) on the iGPU

Code: [`intrinsic_inference/assets/inference_service/`](intrinsic_inference/assets/inference_service/), tests: [`intrinsic_inference/assets/inference_service/testdata/amd/`](intrinsic_inference/assets/inference_service/testdata/amd/). The OMTS demo does not use the inference service, so it was tested with its own models: a small generated network and the FoundationPose refiner, each served once on the iGPU and once on the CPU.

| Check | Result |
|---|---|
| Models load on the iGPU | Yes, compiled by MIGraphX; without a GPU they fail to load, with no silent CPU fallback |
| Results, iGPU against CPU | Small network: 0.03 % difference. Refiner: 0.3 % (translation), 1.6 % (rotation), at FP16 with random inputs |
| Refiner latency, direct to Triton | iGPU 143 ms, CPU 841 ms (5.9x) |
| Refiner latency through the Intrinsic service | iGPU 247 ms, CPU 929 ms (3.8x) |
| Restart of the service | Models are back 8 s after Triton starts, from the compiled-program cache |
| Sharing the iGPU with a vision-guided cycle | Cycle succeeds in 149 s while 564 inference requests run without error |

## Deviations from the upstream demo

| What | Upstream | Here | Why |
|---|---|---|---|
| Text prompt for the workpiece | "cuboid" | "block" | On the simulated camera image SAM 3 scores "cuboid" at 0.10 to 0.14, below the threshold. The original PyTorch model gives the same score, so this is not the port. Rendering on the iGPU produces the same image and the same score. |
| Confidence threshold | 0.15 | 0.5 | "block" matches 16 things at 0.15; at 0.5 only the strong candidates are kept. |

Why upstream's "cuboid" passes in their setup is not explained yet.

## Milestones

| Step | Status | Note |
|---|---|---|
| Digital twin runs one full cycle in simulation (blind grid) | Done | CPU only, about 133 s. |
| Pose estimator service on the iGPU in the cluster | Done | Restarts from its compiled-model cache in about 35 s. |
| Vision-guided cycle with the models on the iGPU | Done, with a simulation caveat | Single cycles of 145 to 165 s; detected position within 1 mm of the true position. The pick is real in Gazebo; the hand-over to the vise is not (see Open points). |
| Detection latency in the service | Fixed | 12 to 18 s per detection, down from 30 to 41 s: FoundationPose ran at FP32 in the service and now runs at FP16. |
| Gazebo camera rendering on the iGPU | Done | Simulator image with Mesa 25; its manifest requests `amd.com/gpu` as required and the platform attaches it, no manual step. A vision-guided cycle passes. The only GPU requests in the cluster are `amd.com/gpu`. |
| Three-cycle acceptance run | Fails at cycle 2 | Not caused by the port: after cycle 1 the part is not where the belief world has it, so the camera does not see it (see Open points). |
| Deployment in one step | Done | `bazel run //:omts_solution` with the AMD flags deploys the solution with the AMD pose estimator and simulator. The recovery script was run end to end (18 minutes including the optional inference service) and the full regression suite passes on the cluster it brought up. [`recover_and_install.sh`](intrinsic_runtime/amd/recover_and_install.sh) does it, then registers the workpiece estimator. |
| Build cleanup | Done except one flag | buildifier run on the port's Bazel files; the CUDA toolkit that hipify parses against is assembled by a build rule in [`bazel/hip.bzl`](bazel/hip.bzl) instead of a local path. The SCALE path flag remains. |
| Triton image for AMD | Done | Upstream Triton 2.71 plus a ROCm 10.2 Python layer, defined in [`intrinsic_inference/assets/inference_service/BUILD`](intrinsic_inference/assets/inference_service/BUILD) (`triton_inference_server_amd_image`); the layer and its hashed lock file are in [`bazel/rocm/`](bazel/rocm/). |
| Inference service asset for AMD | Done | `inference_service_amd_asset` with [`inference_service_amd.manifest.textproto`](intrinsic_inference/assets/inference_service/inference_service_amd.manifest.textproto): requires `amd.com/gpu` and mounts a persistent cache for compiled programs. The service code in [`intrinsic_inference/core/`](intrinsic_inference/core/) is unchanged. |
| Model script for the MIGraphX provider | Done | [`intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py`](intrinsic_inference/assets/inference_service/bazel/onnxruntime_migraphx_model.py): serves an ONNX model on the iGPU at FP16 or on the CPU, selected in the model's config; refuses a silent CPU fallback. |
| Test models and client | Done | [`intrinsic_inference/assets/inference_service/testdata/amd/`](intrinsic_inference/assets/inference_service/testdata/amd/): a small generated network and the FoundationPose refiner, each as a GPU and a CPU model asset, and `oip_client.py`, which compares them over the Open Inference Protocol. |
| Triton alone on the iGPU | Passed | All four models load; iGPU and CPU results agree (0.03 % and at most 1.6 %); refiner 143 ms against 841 ms; without a GPU the GPU models fail to load. |
| Inference service on the cluster | Passed | The platform attaches the GPU, the service loads the model assets, results through the cluster gateway match; refiner 247 ms against 929 ms. |
| Restart and model lifecycle | Passed, one upstream bug | Models are back 8 s after Triton starts, from the program cache; uninstall unloads. Installing a new version over an installed model can leave it unloaded ([intrinsic-core issue #14](https://github.com/intrinsic-ai/intrinsic-core/issues/14)). |
| Sharing the iGPU with the demo | Passed | A vision-guided cycle succeeds in 149 s while 564 inference requests run without error; memory is tight. |
| FoundationStereo in the pose estimator service | Done as an option, validated on a synthetic pair only | Build with `foundationstereo_pytorch=True`, or `WITH_FOUNDATIONSTEREO_PYTORCH=1` in [`recover_and_install.sh`](intrinsic_runtime/amd/recover_and_install.sh). The pipeline's own install check `verify_foundationstereo.py` passes inside the deployed image: a texture shifted by 24 px is recovered as 24.00 px (limit 2 px). With depth source `DEPTH_SOURCE_AUTO` the service loads the model and its warmup inference succeeds (10.3 s); the regression suite passes with the model loaded. Limits under Open points. |
| Regression suite | Done, all checks pass | [`intrinsic_runtime/amd/tests/`](intrinsic_runtime/amd/tests/): `run_regression.sh` runs ten checks in three tiers and prints pass or fail for each: the two GPU kernel tests, three models on the iGPU against the CPU, and five cluster checks (pods, GPU requests, pose estimation against the expected pose, the inference service end to end, one vision-guided cycle). |
| NPU | Deferred | Separate plan. |

## Regression suite

One command re-runs the checks behind this report: [`intrinsic_runtime/amd/tests/run_regression.sh`](intrinsic_runtime/amd/tests/run_regression.sh) (how to set it up: [`README.md`](intrinsic_runtime/amd/tests/README.md)).

| Tier | Check | Last result |
|---|---|---|
| Kernels | HDR fusion against OpenCV | Pass |
| Kernels | Image kernels against exact references | Pass |
| Models | Small network, iGPU against CPU | Pass, 0.03 % difference |
| Models | FoundationPose refiner, iGPU against CPU | Pass, 2.7 % difference (limit 3 %), 17x faster |
| Models | FoundationPose scorer, iGPU against CPU | Pass, 0.2 % difference, 15x faster |
| Cluster | All pods running | Pass |
| Cluster | Only `amd.com/gpu` requested, by simulator and pose estimator | Pass |
| Cluster | Pose estimation after a scene reset | Pass, score 0.998, 0.1 mm from the expected pose |
| Cluster | Inference service end to end | Pass, refiner 314 ms on the iGPU against 931 ms on the CPU |
| Cluster | One vision-guided cycle | Pass, 147 s |

The SAM 3 encoders can be added to the model tier with `WITH_SAM3=1`; they are off by default because compiling them needs about 21 GB of memory. Last full run: 27 November, on a cluster freshly brought up by the recovery script, ten of ten checks passed with none skipped. There is no CI: the suite needs the GPU and, for the cluster tier, the deployed demo, so it is run by hand.

## Open points

| Point | Detail |
|---|---|
| Part not held by the vise in Gazebo | Reported upstream as [intrinsic-omts #184](https://github.com/intrinsic-ai/intrinsic-omts/issues/184). Two causes in the simulated cell, neither GPU-related: (1) the vise is actuated only in the belief world: the vise task sets a DIO pin and updates the `schunk_egp_64nnb` joints with `update_world`, and nothing moves the jaws in Gazebo; (2) the gripper's maximum opening (50 mm) is smaller than the workpiece (50.8 mm across the grasped side). The simulator's sticky gripper detaches the part at the vise, but the opened fingers still pinch it, so it leaves with the arm and comes to rest on the enclosure base about 0.3 m away. The belief world records the part as placed, so the unload and return act on a part that is not there and the Executive reports success. A second cycle finds no part where the belief world has it, which is why multi-cycle runs fail in both modes. |
| Deviations from upstream | Prompt "block" and threshold 0.5. The camera view is upstream's own taught frame, so upstream's model sees the same picture; why "cuboid" at 0.15 works for them cannot be settled without an NVIDIA reference run. |
| SAM 3 box decoder | On the CPU until the MIGraphX bug is fixed upstream. |
| Memory | 31 GB of host RAM is tight with three GPU services: during the shared run about 4 GB stayed available and 10 GB was in swap. The machine reserves 96 GB for the GPU in the BIOS; a smaller reservation would give the system more, since the GPU can also use shared memory. Not changed. |
| FP16 accuracy of the refiner | With random inputs the FoundationPose refiner differs from the CPU by 1.6 to 2.7 %, close to the suite's 3 % limit. On real data it does not show: the whole pipeline at FP16 places the part 0.1 mm from the expected pose. |
| FoundationStereo validation | The option is validated with one synthetic stereo pair of known disparity, at four levels (PyTorch alone, the patched pipeline, the deployed image, the service warmup). Not validated: real camera images; the input normalisation, which a synthetic pair cannot catch; a comparison with NVIDIA's TensorRT output (no NVIDIA machine); and a pose estimate that takes its depth from stereo, because the demo's camera supplies hardware depth. The regression suite has no FoundationStereo check yet. Next step: a real stereo pair with ground-truth disparity (for example Middlebury) through the service's processor. |
| Software HDR in a deployment | The HDR kernels are tested on their own. In this demo they are linked into the simulator, which loads the AMD runtime, but nothing requests an HDR capture, and the demo's camera service (a ROS driver behind a proxy) does not use the GPU. |
| Based on a release, not on current upstream | `AMD_acceleration` is based on Intrinsic Core release 20261022.0, the one OMTS pins: OMTS does not build against newer upstream, and the pose estimator must match that release's train service. Moving the port forward waits for OMTS to adopt a newer release. |
| SCALE path | One build flag still names a local directory, for the optional SCALE reference build only. |

## Known behaviour in the videos

On the way into the CNC the arm turns almost a full revolution and flips its elbow. This is the motion the planner chooses, confirmed in the joint data, not a display error. The upstream demo GIF shows the same move.

---

Upstream projects: [intrinsic-ai/intrinsic-core](https://github.com/intrinsic-ai/intrinsic-core), [intrinsic-ai/intrinsic-omts](https://github.com/intrinsic-ai/intrinsic-omts).
