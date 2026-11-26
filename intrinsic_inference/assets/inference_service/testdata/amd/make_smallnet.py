"""Generates smallnet.onnx: three conv layers with fixed weights, 1x3x64x64 -> 1x10."""
import sys
import torch

torch.manual_seed(0)
net = torch.nn.Sequential(
    torch.nn.Conv2d(3, 16, 3, stride=2, padding=1), torch.nn.ReLU(),
    torch.nn.Conv2d(16, 32, 3, stride=2, padding=1), torch.nn.ReLU(),
    torch.nn.Conv2d(32, 64, 3, stride=2, padding=1), torch.nn.ReLU(),
    torch.nn.AdaptiveAvgPool2d(1), torch.nn.Flatten(), torch.nn.Linear(64, 10),
).eval()
torch.onnx.export(net, torch.zeros(1, 3, 64, 64), sys.argv[1], input_names=["input"],
                  output_names=["output"], opset_version=17, dynamo=False)
