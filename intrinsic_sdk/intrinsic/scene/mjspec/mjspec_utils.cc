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

#include "intrinsic/scene/mjspec/mjspec_utils.h"

#include <string>

#include "absl/base/nullability.h"
#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "intrinsic/util/status/status_builder.h"
#include "mujoco/mjspec.h"
#include "mujoco/mujoco.h"

namespace intrinsic {
namespace mjspec {

absl::Status SetElementName(mjSpec* absl_nonnull spec,
                            mjsElement* absl_nonnull element,
                            absl::string_view name) {
  const std::string name_str(name);
  if (mjs_setName(element, name_str.c_str()) != 0) {
    return intrinsic::InvalidArgumentErrorBuilder()
           << "Failed to set MuJoCo element name '" << name
           << "': " << mjs_getError(spec);
  }
  return absl::OkStatus();
}

}  // namespace mjspec
}  // namespace intrinsic
