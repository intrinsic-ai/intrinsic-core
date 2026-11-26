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

"""Triton Python-backend model running an ONNX file on AMD GPUs.

Use as the `model.py` of a model whose `config.pbtxt` says `backend: "python"`
and whose version directory holds `model.onnx`. The model runs on ONNX
Runtime's MIGraphX execution provider (ROCm 10.2); this file is the one place
where the execution provider is selected. Parameters in `config.pbtxt`:

  parameters { key: "precision" value { string_value: "fp16" } }   # or fp32
  parameters { key: "device" value { string_value: "gpu" } }       # or cpu

The compiled program is cached as an ONNX Runtime EP-context file, in
/models-cache (or $MIGRAPHX_CACHE_DIR) when that directory exists, otherwise
next to the model, so later loads skip compilation.
"""

import hashlib
import json
import logging
import os
import pathlib

import numpy as np
import onnxruntime as ort
import triton_python_backend_utils as pb_utils

MIGRAPHX_EP = "MIGraphXExecutionProvider"
_ep_registered = False


def _gpu_devices():
  global _ep_registered
  if not _ep_registered:
    import onnxruntime_ep_migraphx as ep  # pylint: disable=g-import-not-at-top

    ort.register_execution_provider_library(MIGRAPHX_EP, ep.get_library_path())
    _ep_registered = True
  return [d for d in ort.get_ep_devices() if d.ep_name == MIGRAPHX_EP]


def _pin_free_dimensions(options, onnx_path, config):
  """Fixes symbolic input dims from the Triton config so the program can be cached."""
  # Read the graph inputs through ONNX Runtime itself (unoptimised, on the CPU
  # provider) so the image needs no separate onnx package.
  probe_options = ort.SessionOptions()
  probe_options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_DISABLE_ALL
  probe = ort.InferenceSession(
      str(onnx_path), probe_options, providers=["CPUExecutionProvider"]
  )
  dims = {i["name"]: i["dims"] for i in config.get("input", [])}
  max_batch = int(config.get("max_batch_size", 0))
  pinned = {}
  for value in probe.get_inputs():
    shape = dims.get(value.name)
    if shape is None:
      continue
    if max_batch:
      shape = [max_batch] + list(shape)
    for index, dim in enumerate(value.shape):
      if isinstance(dim, str) and index < len(shape) and int(shape[index]) > 0:
        pinned[dim] = int(shape[index])
  for name, size in pinned.items():
    options.add_free_dimension_override_by_name(name, size)


def _cache_path(model_name, onnx_path, precision, version_dir):
  """Where the compiled program is kept.

  The model directory is rewritten whenever the model is (re)installed, and in
  the inference service it does not survive a pod restart. If the cache
  directory exists, the program goes there, keyed by the content of the ONNX
  file so a changed model never picks up a stale program.
  """
  cache_dir = pathlib.Path(os.environ.get("MIGRAPHX_CACHE_DIR", "/models-cache"))
  if not cache_dir.is_dir() or not os.access(cache_dir, os.W_OK):
    return version_dir / f"model.{precision}.ctx.onnx"
  digest = hashlib.sha256()
  with open(onnx_path, "rb") as f:
    for chunk in iter(lambda: f.read(1 << 20), b""):
      digest.update(chunk)
  return cache_dir / f"{model_name}.{precision}.{digest.hexdigest()[:16]}.ctx.onnx"


class TritonPythonModel:
  """Loads model.onnx on the MIGraphX provider and answers inference requests."""

  def initialize(self, args):
    config = json.loads(args["model_config"])
    params = {k: v["string_value"] for k, v in config.get("parameters", {}).items()}
    precision = params.get("precision", "fp16")
    device = params.get("device", "gpu")
    version_dir = pathlib.Path(args["model_repository"]) / args["model_version"]
    onnx_path = version_dir / "model.onnx"

    options = ort.SessionOptions()
    source = onnx_path
    if device == "gpu":
      options.add_provider_for_devices(
          _gpu_devices(),
          {"device_id": "0", "migraphx_fp16_enable": "1" if precision == "fp16" else "0"},
      )
      cache = _cache_path(args["model_name"], onnx_path, precision, version_dir)
      if cache.is_file():
        source = cache
      else:
        _pin_free_dimensions(options, onnx_path, config)
        options.add_session_config_entry("ep.context_enable", "1")
        options.add_session_config_entry("ep.context_file_path", str(cache))
        options.add_session_config_entry("ep.context_embed_mode", "1")
    self.session = ort.InferenceSession(str(source), options)
    if device == "gpu" and MIGRAPHX_EP not in self.session.get_providers():
      raise pb_utils.TritonModelException(
          f"{onnx_path} did not load on {MIGRAPHX_EP}: {self.session.get_providers()}"
      )
    self.output_names = [o["name"] for o in config["output"]]
    self.input_names = [i["name"] for i in config["input"]]
    logging.info("%s on %s (%s)", onnx_path, self.session.get_providers()[0], precision)

  def execute(self, requests):
    responses = []
    for request in requests:
      feed = {
          name: pb_utils.get_input_tensor_by_name(request, name).as_numpy()
          for name in self.input_names
      }
      outputs = self.session.run(self.output_names, feed)
      responses.append(
          pb_utils.InferenceResponse(
              output_tensors=[
                  pb_utils.Tensor(name, np.ascontiguousarray(value))
                  for name, value in zip(self.output_names, outputs)
              ]
          )
      )
    return responses

  def finalize(self):
    self.session = None
