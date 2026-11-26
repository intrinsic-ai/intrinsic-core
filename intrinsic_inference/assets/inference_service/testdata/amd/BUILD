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

"""Model assets for testing the inference service on AMD GPUs.

Each model exists twice: on the MIGraphX execution provider (`*_gpu`) and on
the CPU provider (`*_cpu`), served by the same Python-backend model.py.
oip_client.py sends identical inputs to both and compares outputs and latency.
"""

load("//intrinsic_inference/assets/inference_service/bazel:intrinsic_mlmodel.bzl", "intrinsic_mlmodel")

package(default_visibility = ["//visibility:private"])

exports_files([
    "make_smallnet.py",
    "oip_client.py",
])

# A data asset only takes files of its own package, so the shared model.py and
# the refiner (an external download) are copied in.
genrule(
    name = "model_py",
    srcs = ["//intrinsic_inference/assets/inference_service/bazel:onnxruntime_migraphx_model.py"],
    outs = ["model.py"],
    cmd = "cp $< $@",
)

genrule(
    name = "refiner_onnx",
    srcs = ["@foundationpose_refine_onnx//file"],
    outs = ["refiner_net.onnx"],
    cmd = "cp $< $@",
)

# smallnet.onnx: three convolutions with fixed weights (make_smallnet.py).
# refiner: the FoundationPose refiner at batch 42.
[
    intrinsic_mlmodel(
        name = model + "_" + device,
        config = model + "_" + device + ".pbtxt",
        description = "Inference service test model (%s on the %s provider)." % (model, device),
        display_name = "AMD test %s %s" % (model, device),
        id = "ai.intrinsic.amd_test_%s_%s" % (model, device),
        model_files = {
            "model.py": "1/model.py",
            onnx: "1/model.onnx",
        },
        tags = ["manual"],
    )
    for model, onnx in [
        ("smallnet", "smallnet.onnx"),
        ("refiner", "refiner_net.onnx"),
    ]
    for device in [
        "gpu",
        "cpu",
    ]
]
