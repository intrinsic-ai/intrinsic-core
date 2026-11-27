"""FoundationStereo (NVIDIA TAO PyTorch model, commercial checkpoint) on the AMD GPU.

Runs the synthetic shifted-texture pair of the pipeline's
tools/verify_foundationstereo.py (true disparity known, tolerance 2 px) and
times the forward pass under the selected optimisations.
"""

import argparse
import json
import os
import time

import foundationstereo_tao_loader as tao_loader  # registers the TAO import hooks
import numpy as np

IMAGENET_MEAN = np.array([0.485, 0.456, 0.406], dtype=np.float32)
IMAGENET_STD = np.array([0.229, 0.224, 0.225], dtype=np.float32)


def make_synthetic_pair(height, width, shift_px, seed=0):
  # Same construction as tools/verify_foundationstereo.py.
  rng = np.random.default_rng(seed)
  coarse = rng.random((height // 8 + 1, width // 8 + 1, 3), dtype=np.float32)
  texture = np.repeat(np.repeat(coarse, 8, axis=0), 8, axis=1)[:height, :width]
  k = 3
  padded = np.pad(texture, ((k, k), (k, k), (0, 0)), mode="edge")
  blurred = np.zeros_like(texture)
  for dy in range(-k, k + 1):
    for dx in range(-k, k + 1):
      blurred += padded[k + dy : k + dy + height, k + dx : k + dx + width]
  blurred /= (2 * k + 1) ** 2
  left = (blurred * 255.0).astype(np.uint8)
  right = np.empty_like(left)
  right[:, : width - shift_px] = left[:, shift_px:]
  right[:, width - shift_px :] = left[:, width - 1 : width]
  return left, right


def main():
  p = argparse.ArgumentParser()
  p.add_argument("--checkpoint", required=True)
  p.add_argument("--height", type=int, default=320)
  p.add_argument("--width", type=int, default=736)
  p.add_argument("--iters", type=int, default=22)
  p.add_argument("--shift-px", type=int, default=24)
  p.add_argument(
      "--fp16", action="store_true", help="autocast (mixed_precision)"
  )
  p.add_argument("--channels-last", action="store_true")
  p.add_argument(
      "--conv-search",
      action="store_true",
      help="torch.backends.cudnn.benchmark (MIOpen find)",
  )
  p.add_argument(
      "--compile", default="", help="torch.compile mode, e.g. default"
  )
  p.add_argument("--device", default="cuda")
  p.add_argument("--no-grad", action="store_true")
  p.add_argument("--runs", type=int, default=5)
  p.add_argument("--label", default="")
  a = p.parse_args()

  import torch

  torch.backends.cudnn.benchmark = a.conv_search
  model, sd, cfg = tao_loader.build(
      a.checkpoint, encoder="vits", mixed_precision=a.fp16
  )
  model.load_state_dict(sd, strict=True)
  model = model.eval().to(a.device)
  model.dx = model.dx.to(a.device)
  if a.channels_last:
    model = model.to(memory_format=torch.channels_last)
  fwd = model
  if a.compile:
    fwd = torch.compile(model, mode=a.compile)

  left, right = make_synthetic_pair(a.height, a.width, a.shift_px)

  def prep(im):
    x = (im.astype(np.float32) / 255.0 - IMAGENET_MEAN) / IMAGENET_STD
    return torch.from_numpy(x.transpose(2, 0, 1)[None]).to(a.device)

  l, r = prep(left), prep(right)

  def sync():
    if a.device == "cuda":
      torch.cuda.synchronize()

  times = []
  with torch.no_grad() if a.no_grad else torch.inference_mode():
    for i in range(a.runs + 1):
      t = time.perf_counter()
      disp = fwd(l, r, iters=a.iters, test_mode=True)
      sync()
      times.append(time.perf_counter() - t)
      print(f"run {i}: {times[-1]:.3f} s", flush=True)
  d = disp[0, 0].float().cpu().numpy()
  m = max(a.shift_px, 16)
  interior = d[m:-m, m : a.width - m]
  finite = np.isfinite(interior) & (interior > 0)
  med = float(np.median(interior[finite])) if finite.any() else float("nan")
  out = {
      "label": a.label,
      "device": a.device,
      "hw": [a.height, a.width],
      "iters": a.iters,
      "fp16": a.fp16,
      "channels_last": a.channels_last,
      "conv_search": a.conv_search,
      "compile": a.compile,
      "first_s": round(times[0], 3),
      "steady_s": round(float(np.median(times[1:])), 3),
      "median_disparity": round(med, 3),
      "error_px": round(abs(med - a.shift_px), 3),
      "valid": round(float(finite.mean()), 4),
      "peak_gpu_gb": round(torch.cuda.max_memory_allocated() / 2**30, 2)
      if a.device == "cuda"
      else None,
      "ok": bool(finite.mean() >= 0.9 and abs(med - a.shift_px) <= 2.0),
  }
  print("RESULT " + json.dumps(out), flush=True)


if __name__ == "__main__":
  main()
