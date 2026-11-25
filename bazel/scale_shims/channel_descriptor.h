// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Forwarding header for the SCALE build. SCALE ships no texture
// <channel_descriptor.h>; the cudaChannelFormatDesc type the GPU libraries
// use is declared by <cuda_runtime.h>. Keeping this shim in the build rules
// lets the CUDA sources stay unchanged.

#ifndef INTRINSIC_BAZEL_SCALE_SHIMS_CHANNEL_DESCRIPTOR_H_
#define INTRINSIC_BAZEL_SCALE_SHIMS_CHANNEL_DESCRIPTOR_H_

#include <cuda_runtime.h>

#endif  // INTRINSIC_BAZEL_SCALE_SHIMS_CHANNEL_DESCRIPTOR_H_
