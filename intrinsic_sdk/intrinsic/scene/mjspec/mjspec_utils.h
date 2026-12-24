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

#ifndef INTRINSIC_SCENE_MJSPEC_MJSPEC_UTILS_H_
#define INTRINSIC_SCENE_MJSPEC_MJSPEC_UTILS_H_

#include "absl/base/nullability.h"
#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "mujoco/mjspec.h"

namespace intrinsic {
namespace mjspec {

// MuJoCo geom group used for collision geometries.
inline constexpr int kCollisionGeomGroup = 3;

// Returns OK if the name of `element` was set successfully.
absl::Status SetElementName(mjSpec* absl_nonnull spec,
                            mjsElement* absl_nonnull element,
                            absl::string_view name);

}  // namespace mjspec
}  // namespace intrinsic

#endif  // INTRINSIC_SCENE_MJSPEC_MJSPEC_UTILS_H_
