#!/usr/bin/env python3
# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""GPU-against-CPU parity of ONNX models on an AMD GPU (regression tier 2).

Runs each model once on ONNX Runtime's CPU provider (FP32) and once on the
MIGraphX execution provider (FP16), with the same fixed random inputs, and
checks that the outputs agree. Needs the GPU and the Python environment of
bazel/rocm/requirements_rocm_10_2_py311.txt; no cluster.

  model_parity.py <name>=<model.onnx>[:dim=value,...][@tolerance] ...

`dim=value` pins a symbolic input dimension (e.g. batch_size=42). The
tolerance is the allowed max abs difference relative to the largest CPU
output value (default 0.03). Prints one PASS/FAIL line per model and exits
non-zero if any model fails.
"""

import sys
import time

import numpy as np
import onnxruntime as ort

MIGRAPHX_EP = "MIGraphXExecutionProvider"
_NP_TYPES = {
    "tensor(float)": np.float32,
    "tensor(float16)": np.float16,
    "tensor(int64)": np.int64,
    "tensor(int32)": np.int32,
    "tensor(bool)": np.bool_,
}


def _gpu_devices():
  import onnxruntime_ep_migraphx as ep  # pylint: disable=g-import-not-at-top

  ort.register_execution_provider_library(MIGRAPHX_EP, ep.get_library_path())
  return [d for d in ort.get_ep_devices() if d.ep_name == MIGRAPHX_EP]


def _feeds(session, pins):
  rng = np.random.default_rng(0)
  feeds = {}
  for value in session.get_inputs():
    shape = [pins.get(d, 1) if isinstance(d, str) else d for d in value.shape]
    dtype = _NP_TYPES[value.type]
    if np.issubdtype(dtype, np.floating):
      feeds[value.name] = rng.standard_normal(shape).astype(dtype)
    elif dtype is np.bool_:
      feeds[value.name] = np.ones(shape, dtype)
    else:
      feeds[value.name] = rng.integers(0, 10, shape).astype(dtype)
  return feeds


def _timed(session, feeds, runs=5):
  session.run(None, feeds)
  start = time.perf_counter()
  for _ in range(runs):
    outputs = session.run(None, feeds)
  return outputs, (time.perf_counter() - start) / runs * 1e3


def check(name, path, pins, tolerance, devices):
  cpu = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
  feeds = _feeds(cpu, pins)
  cpu_out, cpu_ms = _timed(cpu, feeds, runs=2)

  options = ort.SessionOptions()
  for dim, size in pins.items():
    options.add_free_dimension_override_by_name(dim, size)
  options.add_provider_for_devices(devices, {"device_id": "0", "migraphx_fp16_enable": "1"})
  gpu = ort.InferenceSession(path, options)
  if MIGRAPHX_EP not in gpu.get_providers():
    print(f"FAIL {name}: not on {MIGRAPHX_EP}: {gpu.get_providers()}")
    return False
  gpu_out, gpu_ms = _timed(gpu, feeds)

  worst = 0.0
  for a, b in zip(gpu_out, cpu_out):
    a, b = np.asarray(a, np.float64), np.asarray(b, np.float64)
    worst = max(worst, float(np.abs(a - b).max()) / max(float(np.abs(b).max()), 1e-9))
  ok = worst <= tolerance
  print(
      f"{'PASS' if ok else 'FAIL'} {name}: relative difference {worst:.2e}"
      f" (limit {tolerance:.0e}), gpu {gpu_ms:.1f} ms, cpu {cpu_ms:.1f} ms,"
      f" {cpu_ms / gpu_ms:.1f}x"
  )
  return ok


def main(argv):
  devices = _gpu_devices()
  if not devices:
    print("FAIL: no MIGraphX device found")
    return 1
  ok = True
  for spec in argv:
    spec, _, tolerance = spec.partition("@")
    name, _, rest = spec.partition("=")
    path, _, pin_spec = rest.partition(":")
    pins = {k: int(v) for k, v in (p.split("=") for p in pin_spec.split(",") if p)}
    try:
      ok &= check(name, path, pins, float(tolerance or 0.03), devices)
    except Exception as e:  # pylint: disable=broad-except
      print(f"FAIL {name}: {type(e).__name__}: {str(e)[:200]}")
      ok = False
  return 0 if ok else 1


if __name__ == "__main__":
  sys.exit(main(sys.argv[1:]))
