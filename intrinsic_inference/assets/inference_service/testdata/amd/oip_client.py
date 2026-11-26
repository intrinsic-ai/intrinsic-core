"""Open Inference Protocol client: compares the gpu and cpu variant of a model.

Sends the same fixed random inputs to <model>_gpu and <model>_cpu on a Triton
or Intrinsic inference endpoint, reports the output difference and latency.
"""
import sys
import time

import numpy as np
import tritonclient.grpc as grpcclient

HEADERS = None

MODELS = {
    "smallnet": ({"input": (1, 3, 64, 64)}, ["output"]),
    "refiner": ({"inputA": (42, 6, 160, 160), "inputB": (42, 6, 160, 160)}, ["trans", "rot"]),
}


def infer(client, name, feeds, outputs):
  inputs = []
  for key, value in feeds.items():
    tensor = grpcclient.InferInput(key, list(value.shape), "FP32")
    tensor.set_data_from_numpy(value)
    inputs.append(tensor)
  result = client.infer(name, inputs, outputs=[grpcclient.InferRequestedOutput(o) for o in outputs], headers=HEADERS)
  return {o: result.as_numpy(o) for o in outputs}


def timed(client, name, feeds, outputs, count):
  infer(client, name, feeds, outputs)  # warm-up
  samples = []
  for _ in range(count):
    start = time.perf_counter()
    infer(client, name, feeds, outputs)
    samples.append((time.perf_counter() - start) * 1e3)
  return np.percentile(samples, 50), np.percentile(samples, 95)


def main(url, count, prefix=""):
  client = grpcclient.InferenceServerClient(url)
  rng = np.random.default_rng(0)
  ok = True
  for model, (shapes, outputs) in MODELS.items():
    feeds = {k: rng.standard_normal(s, dtype=np.float32) for k, s in shapes.items()}
    gpu = infer(client, prefix + model + "_gpu", feeds, outputs)
    cpu = infer(client, prefix + model + "_cpu", feeds, outputs)
    for o in outputs:
      err = float(np.abs(gpu[o] - cpu[o]).max())
      scale = float(np.abs(cpu[o]).max())
      rel = err / max(scale, 1e-9)
      ok &= rel < 2e-2
      print(f"{model}.{o}: max abs diff {err:.5f} (cpu max |value| {scale:.4f}, relative {rel:.2e})")
    g50, g95 = timed(client, prefix + model + "_gpu", feeds, outputs, count)
    c50, c95 = timed(client, prefix + model + "_cpu", feeds, outputs, count)
    print(f"{model}: gpu p50 {g50:.1f} ms p95 {g95:.1f} ms | cpu p50 {c50:.1f} ms p95 {c95:.1f} ms | speed-up {c50 / g50:.1f}x")
  print("RESULT:", "PASS" if ok else "FAIL")
  return 0 if ok else 1


if __name__ == "__main__":
  # Usage: oip_client.py <host:port> [requests] [model name prefix] [service
  # instance name, when going through the Intrinsic gateway]; the
  # Intrinsic service names models by asset id: prefix "ai.intrinsic.amd_test_".
  if len(sys.argv) > 4:
    HEADERS = {"x-resource-instance-name": sys.argv[4]}
  sys.exit(main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 100, *sys.argv[3:4]))
