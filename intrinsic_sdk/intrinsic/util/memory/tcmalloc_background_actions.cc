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

#include "intrinsic/util/memory/tcmalloc_background_actions.h"

#include <cstddef>
#include <cstdlib>

#include "absl/log/log.h"
#include "absl/strings/numbers.h"
#include "intrinsic/util/thread/thread.h"
#include "tcmalloc/malloc_extension.h"

namespace intrinsic {
namespace {

constexpr const char* kMallocReleaseBytesPerSecEnvVar =
    "MALLOC_RELEASE_BYTES_PER_SEC";

size_t ResolveReleaseBytesPerSec(size_t default_release_bytes_per_sec) {
  const char* env_rate = std::getenv(kMallocReleaseBytesPerSecEnvVar);
  if (env_rate == nullptr) {
    return default_release_bytes_per_sec;
  }
  size_t parsed_rate = 0;
  if (absl::SimpleAtoi(env_rate, &parsed_rate)) {
    return parsed_rate;
  }
  LOG(WARNING) << "Invalid " << kMallocReleaseBytesPerSecEnvVar << " value '"
               << env_rate << "'; falling back to default release rate of "
               << default_release_bytes_per_sec << " bytes/s.";
  return default_release_bytes_per_sec;
}

}  // namespace

ScopedTcmallocBackgroundActions::ScopedTcmallocBackgroundActions(
    size_t default_release_bytes_per_sec)
    : original_release_rate_(
          tcmalloc::MallocExtension::GetBackgroundReleaseRate()),
      original_enabled_(
          tcmalloc::MallocExtension::GetBackgroundProcessActionsEnabled()) {
  const size_t release_bytes_per_sec =
      ResolveReleaseBytesPerSec(default_release_bytes_per_sec);
  tcmalloc::MallocExtension::SetBackgroundReleaseRate(
      tcmalloc::MallocExtension::BytesPerSecond{release_bytes_per_sec});
  if (release_bytes_per_sec > 0 &&
      tcmalloc::MallocExtension::NeedsProcessBackgroundActions()) {
    // Ensure background actions are enabled in case a previous guard disabled
    // them in the same process.
    tcmalloc::MallocExtension::SetBackgroundProcessActionsEnabled(true);
    thread_ = Thread(&tcmalloc::MallocExtension::ProcessBackgroundActions);
  }
}

ScopedTcmallocBackgroundActions::~ScopedTcmallocBackgroundActions() {
  if (thread_.joinable()) {
    tcmalloc::MallocExtension::SetBackgroundProcessActionsEnabled(false);
    thread_.join();
  }
  tcmalloc::MallocExtension::SetBackgroundReleaseRate(original_release_rate_);
  tcmalloc::MallocExtension::SetBackgroundProcessActionsEnabled(
      original_enabled_);
}

}  // namespace intrinsic
