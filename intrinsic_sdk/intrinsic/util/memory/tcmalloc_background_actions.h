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

#ifndef INTRINSIC_UTIL_MEMORY_TCMALLOC_BACKGROUND_ACTIONS_H_
#define INTRINSIC_UTIL_MEMORY_TCMALLOC_BACKGROUND_ACTIONS_H_

#include <cstddef>

#include "intrinsic/util/thread/thread.h"
#include "tcmalloc/malloc_extension.h"

namespace intrinsic {

// Default background memory release rate for TCMalloc (25 MiB/s).
inline constexpr size_t kDefaultTcmallocReleaseBytesPerSec =
    size_t{25} * 1024 * 1024;

// Configures TCMalloc's background memory release rate (respecting the
// MALLOC_RELEASE_BYTES_PER_SEC environment variable if set to a non-negative
// integer) and runs tcmalloc::MallocExtension::ProcessBackgroundActions() on a
// background thread for the lifetime of this guard when running under TCMalloc.
// ProcessBackgroundActions() performs TCMalloc's background cache reclamation
// and maintenance (such as per-CPU and transfer cache reclamation,
// slab/size-class resizing, and hugepage filler maintenance) in addition to
// releasing free page-heap memory at the configured rate. Restores the previous
// release rate and background process actions enabled state upon destruction.
//
// Acts as a safe no-op without spawning a thread when the binary is not linked
// with TCMalloc or when the effective release rate is 0 bytes/s.
class ScopedTcmallocBackgroundActions {
 public:
  explicit ScopedTcmallocBackgroundActions(
      size_t default_release_bytes_per_sec);
  ~ScopedTcmallocBackgroundActions();

  ScopedTcmallocBackgroundActions(const ScopedTcmallocBackgroundActions&) =
      delete;
  ScopedTcmallocBackgroundActions& operator=(
      const ScopedTcmallocBackgroundActions&) = delete;

 private:
  tcmalloc::MallocExtension::BytesPerSecond original_release_rate_{0};
  // Stores the pre-guard GetBackgroundProcessActionsEnabled() state so it can
  // be restored in the destructor after stopping thread_.
  bool original_enabled_ = false;
  Thread thread_;
};

}  // namespace intrinsic

#endif  // INTRINSIC_UTIL_MEMORY_TCMALLOC_BACKGROUND_ACTIONS_H_
