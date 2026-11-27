"""Loads NVIDIA TAO's FoundationStereo model code without the TAO package __init__ chain.

The TAO package initialisers import the training stack (Lightning, ONNX export
patches, encrypted checkpoint support). Inference needs none of it, so packages
under nvidia_tao_pytorch are registered as empty packages and the two training
only imports of the feature extractor are replaced by placeholders.
"""

import importlib.abc
import importlib.machinery
import os
import sys
import types

TAO_ROOT = os.environ.get("TAO_ROOT", "/mnt/models/opt/src/tao-pytorch")
_PLACEHOLDERS = {
    "nvidia_tao_pytorch.core.utils.ptm_utils": {
        "load_pretrained_weights": None
    },
    "nvidia_tao_pytorch.cv.depth_net.model.mono_depth.pl_mono_model": {
        "MonoDepthNetPlModel": None
    },
    "nvidia_tao_pytorch.core.distributed.comm": {"get_global_rank": lambda: 0},
    "nvidia_tao_pytorch.cv.depth_net.utils.frame_utils": {"write_pfm": None},
    "nvidia_tao_pytorch.core.loggers.api_logging": {},
}


# Packages whose __init__ pulls in the training stack.
_EMPTY = set(
    os.environ.get(
        "TAO_EMPTY_PACKAGES",
        "nvidia_tao_pytorch.cv,nvidia_tao_pytorch.cv.backbone_v2,"
        "nvidia_tao_pytorch.cv.depth_net.model.mono_depth,"
        "nvidia_tao_pytorch.cv.depth_net.model.stereo_depth",
    ).split(",")
)


class _Registry:
  """Stands in for the fvcore backbone registry; inference builds by class."""

  def register(self, obj=None):
    return obj if obj is not None else (lambda o: o)


class _EmptyPackages(importlib.abc.MetaPathFinder, importlib.abc.Loader):

  def find_spec(self, name, path, target=None):
    if not name.startswith("nvidia_tao_pytorch"):
      return None
    if name in _PLACEHOLDERS:
      return importlib.machinery.ModuleSpec(name, self)
    d = os.path.join(TAO_ROOT, *name.split("."))
    if name in _EMPTY and os.path.isdir(d):
      spec = importlib.machinery.ModuleSpec(name, self, is_package=True)
      spec.submodule_search_locations = [d]
      return spec
    return None

  def create_module(self, spec):
    return None

  def exec_module(self, module):
    for k, v in _PLACEHOLDERS.get(module.__name__, {}).items():
      setattr(module, k, v)
    if module.__name__ == "nvidia_tao_pytorch.cv.backbone_v2":
      module.BACKBONE_REGISTRY = _Registry()


sys.path.insert(0, TAO_ROOT)
sys.meta_path.insert(0, _EmptyPackages())


def model_config(**overrides):
  from nvidia_tao_pytorch.config.depth_net.model import DepthNetModelConfig
  from omegaconf import OmegaConf

  cfg = OmegaConf.structured(DepthNetModelConfig)
  OmegaConf.set_struct(cfg, False)
  cfg.model_type = "FoundationStereo"
  for k, v in overrides.items():
    OmegaConf.update(cfg, k, v, force_add=True)
  return cfg


def build(checkpoint, **overrides):
  from nvidia_tao_pytorch.cv.depth_net.model.stereo_depth.foundation_stereo.foundation_stereo import FoundationStereo
  import torch

  cfg = model_config(**overrides)
  model = FoundationStereo(cfg, export=False)
  ck = torch.load(checkpoint, map_location="cpu", weights_only=True)
  sd = {
      k[len("model.") :]: v
      for k, v in ck["state_dict"].items()
      if k.startswith("model.")
  }
  return model, sd, cfg
