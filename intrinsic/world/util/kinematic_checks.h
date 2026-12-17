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

#ifndef INTRINSIC_WORLD_UTIL_KINEMATIC_CHECKS_H_
#define INTRINSIC_WORLD_UTIL_KINEMATIC_CHECKS_H_

#include "absl/status/status.h"
#include "intrinsic/world/world.h"

namespace intrinsic {

// Checks that every robot in `world` has a DoF kinematic view, and that every
// robot with a Cartesian kinematic view has valid kinematic views and a
// constructible collision checker. Robots without a Cartesian kinematic view
// are skipped with a warning.
absl::Status CheckKinematics(const World& world);

}  // namespace intrinsic

#endif  // INTRINSIC_WORLD_UTIL_KINEMATIC_CHECKS_H_
