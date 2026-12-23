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

#include "gz/sim/components/Factory.hh"
#include "intrinsic/simulation/gazebo/components/detachable_joint_kinematic_components.h"

namespace intrinsic::simulation {

GZ_SIM_REGISTER_COMPONENT("intrinsic_components.DisableKinematicInheritance",
                          DisableKinematicInheritance)
GZ_SIM_REGISTER_COMPONENT("intrinsic_components.PromotedKinematicLink",
                          PromotedKinematicLink)
GZ_SIM_REGISTER_COMPONENT("intrinsic_components.PendingKinematicVelocityReset",
                          PendingKinematicVelocityReset)
GZ_SIM_REGISTER_COMPONENT("intrinsic_components.HybridPhysicsMode",
                          HybridPhysicsMode)

}  // namespace intrinsic::simulation
