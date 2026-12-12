# Regression suite for the AMD port (`intrinsic_runtime/amd/tests/`)

```bash
intrinsic_runtime/amd/tests/run_regression.sh            # everything
intrinsic_runtime/amd/tests/run_regression.sh models     # one tier
```

One line per check (`PASS`, `FAIL` or `SKIP`), `RESULT: PASS` at the end and
a non-zero exit code on any failure. Logs go to `$LOG_DIR`.

| Tier | Checks | Needs | Time |
|---|---|---|---|
| `kernels` | `hdr_mertens_test` (HDR fusion against OpenCV) and `image_proc_test` (pixelwise, resize, smoothing, pyramids against exact references), built with `--//bazel:gpu_backend=hip` | the GPU, ROCm 10.2: the compiler from `/opt/rocm/core-10.2`, the runtime from the Python environment (below) | minutes, more on a cold build |
| `models` | `model_parity.py`: each ONNX model on the MIGraphX provider (FP16) against the CPU provider (FP32) with fixed random inputs: the generated `smallnet`, the FoundationPose refiner and scorer; SAM 3 encoders with `WITH_SAM3=1` | the GPU, a Python environment (below), the model files | under a minute without SAM 3 |
| `cluster` | all pods running; only `amd.com/gpu` requested, by the simulator and the pose estimator; one pose estimation after a scene reset against the expected pose; the inference service end to end with its test model assets; one vision-guided OMTS cycle | the cluster from `../recover_and_install.sh` | about ten minutes |

## Setup

Python environment for the `kernels` and `models` tiers and the inference
client, from the repository's hashed lock file. Its `rocm-sdk-core` package
is the ROCm 10.2 runtime: the kernel tests load it through
`LD_LIBRARY_PATH`, as the images do, so a different ROCm release in the
host's loader configuration is not used.

```bash
uv venv --python 3.11 /mnt/models/venvs/amd-ort
uv pip install --python /mnt/models/venvs/amd-ort/bin/python \
  --index-strategy unsafe-best-match --require-hashes \
  -r bazel/rocm/requirements_rocm_10_2_py311.txt
uv pip install --python /mnt/models/venvs/amd-ort/bin/python "tritonclient[grpc]"
```

`FP_MODELS_DIR` must hold `refiner_net.onnx` and `score_net.onnx` (the files
of the FoundationPose model asset); without them those two checks are
skipped. The inference service check is skipped unless the
`ai.intrinsic.inference_service_amd` asset is installed.

## What the cluster checks compare against

- **Pose estimation:** the best detection must score at least 0.9 and lie
  within `POSE_TOLERANCE_M` (5 mm) of `EXPECTED_POSE`, the workpiece's
  position in the camera frame after `apply_scene_updates --reset_sim` for
  the default OMTS cell. A different cell or camera mount needs a new value.
- **Inference service:** `testdata/amd/oip_client.py` sends the same inputs
  to the GPU and the CPU variant of each test model through the cluster
  gateway; outputs must agree within 2 %.

## Not automated

`sam3_reference.py` scores an image with the original PyTorch SAM 3
checkpoint. It is the independent reference for "the pose estimator finds
nothing": it needs its own environment with torch and the `sam3` package, so
it is a tool, not a suite check.

## FoundationStereo in PyTorch (not part of `run_regression.sh`)

`foundationstereo_torch.py` runs NVIDIA's commercial FoundationStereo
checkpoint on the AMD GPU with the synthetic stereo pair of the pipeline's
`tools/verify_foundationstereo.py` and prints timing, disparity error and
peak GPU memory. It needs a Python 3.12 environment from
`bazel/rocm/requirements_rocm_10_2.txt` plus `torchvision timm omegaconf scipy
pillow opencv-python-headless matplotlib safetensors`, a clone of
`NVIDIA/tao_pytorch_backend` (`TAO_ROOT`), and
`trainable_foundation_stereo_small.pth` from `nvidia/c-foundationstereo-s`.

```bash
TAO_ROOT=/mnt/models/opt/src/tao-pytorch /mnt/models/venvs/amd-torch/bin/python \
  intrinsic_runtime/amd/tests/foundationstereo_torch.py --fp16 --no-grad \
  --checkpoint /mnt/models/opt/tests/stereo_torch/trainable_foundation_stereo_small.pth
```

Options: `--compile default` (`torch.compile`), `--conv-search`
(`torch.backends.cudnn.benchmark`), `--iters`, `--height`, `--width`.
