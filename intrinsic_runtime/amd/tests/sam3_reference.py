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

"""Scores an image with the original PyTorch SAM 3 checkpoint (reference check).

Independent of the ONNX export, the ONNX Runtime wrapper and MIGraphX: use it
when the pose estimator finds nothing, on the frame the service saw (set
`debug.artifact_dir` in the service config to save it), to tell a port problem
from an image or prompt problem. Needs its own environment with torch and the
`sam3` package at the commit pinned in prepare_sam3_models.sh.

  sam3_reference.py <sam3.pt> <bpe vocab> <image> <prompt> [<prompt> ...]
"""
import sys, warnings
warnings.filterwarnings("ignore")
import torch
from PIL import Image
from sam3.model_builder import build_sam3_image_model
from sam3.model.sam3_image_processor import Sam3Processor

ckpt, bpe, image = sys.argv[1:4]
model = build_sam3_image_model(bpe_path=bpe, device="cpu", checkpoint_path=ckpt, load_from_HF=False)
proc = Sam3Processor(model, device="cpu", confidence_threshold=0.01)
img = Image.open(image).convert("RGB")
with torch.inference_mode(), torch.autocast(device_type="cpu", dtype=torch.bfloat16):
  state = proc.set_image(img)
  for prompt in sys.argv[4:]:
    proc.reset_all_prompts(state)
    out = proc.set_text_prompt(state=state, prompt=prompt)
    s = out["scores"].float().flatten()
    top = torch.sort(s, descending=True).values[:5].tolist()
    b = out["boxes"][int(s.argmax())].tolist() if len(s) else None
    print(f"prompt={prompt!r} n={len(s)} top5={[round(x,4) for x in top]} best_box={[round(x) for x in b] if b else None}", flush=True)
