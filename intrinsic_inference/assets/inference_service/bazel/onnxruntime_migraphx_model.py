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

The compiled program is cached next to the model as an ONNX Runtime
EP-context file, so later loads skip compilation.
"""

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
  import onnx  # pylint: disable=g-import-not-at-top

  graph = onnx.load(str(onnx_path), load_external_data=False).graph
  dims = {i["name"]: i["dims"] for i in config.get("input", [])}
  max_batch = int(config.get("max_batch_size", 0))
  pinned = {}
  for value in graph.input:
    shape = dims.get(value.name)
    if shape is None:
      continue
    if max_batch:
      shape = [max_batch] + list(shape)
    for index, dim in enumerate(value.type.tensor_type.shape.dim):
      if dim.dim_param and index < len(shape) and int(shape[index]) > 0:
        pinned[dim.dim_param] = int(shape[index])
  for name, size in pinned.items():
    options.add_free_dimension_override_by_name(name, size)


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
      cache = version_dir / f"model.{precision}.ctx.onnx"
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
