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

// Forwarding header for the HIP build. hipify-clang maps every CUDA header the
// GPU libraries use except <device_types.h>; everything that header declares is
// provided by <hip/hip_runtime.h>. Keeping this shim in the build rules lets
// the CUDA sources stay unchanged.

#ifndef INTRINSIC_BAZEL_HIP_SHIMS_DEVICE_TYPES_H_
#define INTRINSIC_BAZEL_HIP_SHIMS_DEVICE_TYPES_H_

#include <hip/hip_runtime.h>

#endif  // INTRINSIC_BAZEL_HIP_SHIMS_DEVICE_TYPES_H_
