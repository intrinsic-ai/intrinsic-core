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

// Pooled managed-memory allocator for the HIP build of the GPU libraries.
//
// The CUDA code allocates a fresh managed buffer for every intermediate image
// and frees it when done. On NVIDIA (and under SCALE's runtime) that is cheap
// because the runtime pools; HIP's hipMallocManaged and hipFree cost roughly
// 200 and 130 microseconds each, which on an HDR fusion call adds up to more
// than the kernels themselves. This file interposes the two entry points at
// link time, so every translation unit of a HIP-built binary, host and device
// code alike, allocates through one pool. Pointers the pool does not own are
// passed through to the real hipFree. Set INTRINSIC_HIP_MANAGED_POOL=0 to
// disable the pool at run time.

#include <dlfcn.h>
#include <hip/hip_runtime.h>

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "absl/base/no_destructor.h"

namespace {

using MallocManagedFn = hipError_t (*)(void**, size_t, unsigned int);
using FreeFn = hipError_t (*)(void*);

// Buffers are kept by rounded size so that the recurring image sizes of a
// pipeline hit the same bucket; total cached bytes are capped.
constexpr size_t kRoundBytes = 256 * 1024;
constexpr size_t kMaxCachedBytes = size_t{1} << 30;  // 1 GiB

class ManagedPool {
 public:
  ManagedPool() {
    real_malloc_ =
        reinterpret_cast<MallocManagedFn>(dlsym(RTLD_NEXT, "hipMallocManaged"));
    real_free_ = reinterpret_cast<FreeFn>(dlsym(RTLD_NEXT, "hipFree"));
    const char* env = std::getenv("INTRINSIC_HIP_MANAGED_POOL");
    enabled_ = real_malloc_ != nullptr && real_free_ != nullptr &&
               !(env != nullptr && std::strcmp(env, "0") == 0);
  }

  hipError_t Alloc(void** ptr, size_t size, unsigned int flags) {
    if (!enabled_ || flags != hipMemAttachGlobal) {
      return real_malloc_(ptr, size, flags);
    }
    const size_t rounded = Round(size);
    {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = free_.find(rounded);
      if (it != free_.end() && !it->second.empty()) {
        *ptr = it->second.back();
        it->second.pop_back();
        cached_bytes_ -= rounded;
        live_[*ptr] = rounded;
        return hipSuccess;
      }
    }
    const hipError_t err = real_malloc_(ptr, rounded, flags);
    if (err == hipSuccess) {
      std::lock_guard<std::mutex> lock(mu_);
      live_[*ptr] = rounded;
    }
    return err;
  }

  hipError_t Free(void* ptr) {
    if (ptr == nullptr) return hipSuccess;
    if (enabled_) {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = live_.find(ptr);
      if (it != live_.end()) {
        const size_t rounded = it->second;
        live_.erase(it);
        if (cached_bytes_ + rounded <= kMaxCachedBytes) {
          free_[rounded].push_back(ptr);
          cached_bytes_ += rounded;
          return hipSuccess;
        }
      }
    }
    return real_free_(ptr);
  }

 private:
  static size_t Round(size_t size) {
    return (size + kRoundBytes - 1) / kRoundBytes * kRoundBytes;
  }

  MallocManagedFn real_malloc_ = nullptr;
  FreeFn real_free_ = nullptr;
  bool enabled_ = false;
  std::mutex mu_;
  std::unordered_map<size_t, std::vector<void*>> free_;
  std::unordered_map<void*, size_t> live_;
  size_t cached_bytes_ = 0;
};

ManagedPool& Pool() {
  static absl::NoDestructor<ManagedPool> pool;  // never destroyed on purpose
  return *pool;
}

}  // namespace

extern "C" hipError_t hipMallocManaged(void** ptr, size_t size,
                                       unsigned int flags) {
  return Pool().Alloc(ptr, size, flags);
}

extern "C" hipError_t hipFree(void* ptr) { return Pool().Free(ptr); }
