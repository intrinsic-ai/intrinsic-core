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

#include "intrinsic/perception/core/parallel.h"

#include <cstdlib>
#include <memory>
#include <new>
#include <utility>

#include "absl/base/no_destructor.h"
#include "tbb/global_control.h"

namespace intrinsic::perception::internal {
namespace {

std::unique_ptr<tbb::task_scheduler_handle>& TbbExitHandle() {
  static absl::NoDestructor<std::unique_ptr<tbb::task_scheduler_handle>> handle;
  return *handle;
}

void FinalizeTbbExitHandle() {
  std::unique_ptr<tbb::task_scheduler_handle> handle =
      std::exchange(TbbExitHandle(), nullptr);
  if (handle != nullptr) {
    tbb::finalize(*handle, std::nothrow);
  }
}

}  // namespace

// Attaches a persistent `tbb::task_scheduler_handle` on first TBB entry and
// joins worker threads via `std::atexit` in both tests and production binaries:
// - LIFO ordering: because registration happens lazily after `main()` starts,
//   `FinalizeTbbExitHandle()` runs before file-scope static destructors such as
//   TBB's `__TBB_InitOnce` (and before glibc's `_dl_fini` acquires
//   `dl_load_lock`), even if TBB was only invoked on short-lived non-main
//   threads (e.g., gRPC workers) that already exited.
// - Live detached threads: if another external thread still holds a public
//   arena reference at exit, `tbb::finalize(..., std::nothrow)` sees
//   `my_public_ref_count > 1` and returns `false` immediately without blocking
//   or spinning.
// - Pool lifetime: holding the attached handle keeps idle sleeping TBB worker
//   threads (stacks + TLS) alive until process exit once first used.
// - Shared libraries (`dlclose()`): safe for CPython `pybind11` extensions and
//   TensorFlow custom ops because neither calls `dlclose()` before process
//   exit. Do NOT explicitly `dlclose()` a `.so` that statically links this
//   library (link with `-Wl,-z,nodelete` / `RTLD_NODELETE` instead): `dlclose`
//   invokes `__cxa_atexit` while holding glibc's `dl_load_lock` (risking
//   deadlock), and unloading statically linked oneTBB with live worker threads
//   already crashes on unmapped code pages
//   (https://github.com/uxlfoundation/oneTBB/issues/977).
// - Platform note: `insrc` targets Linux only; Windows DLLs must not call
//   `tbb::finalize` from `atexit` (`DllMain` loader lock).
void EnsureTbbFinalizedAtExit() {
  static const bool kRegistered = [] {
    auto handle = std::make_unique<tbb::task_scheduler_handle>(tbb::attach{});
    TbbExitHandle() = std::move(handle);
    if (std::atexit(&FinalizeTbbExitHandle) != 0) {
      TbbExitHandle().reset();
      return false;
    }
    return true;
  }();
  (void)kRegistered;
}

}  // namespace intrinsic::perception::internal
