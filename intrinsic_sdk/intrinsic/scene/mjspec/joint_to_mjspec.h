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

#ifndef INTRINSIC_SCENE_MJSPEC_JOINT_TO_MJSPEC_H_
#define INTRINSIC_SCENE_MJSPEC_JOINT_TO_MJSPEC_H_

#include <string>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/world/proto/kinematics_component.pb.h"
#include "mujoco/mjspec.h"

namespace intrinsic {
namespace mjspec {

struct JointProperties {
  // Scoped name of the MuJoCo joint.
  std::string joint_name;
  // Pose of the joint outboard frame in the child link's local frame.
  Pose3d child_t_joint;
};

// Adds a MuJoCo joint to `child_body` from `kinematics`, or returns `nullptr`
// for `MOTION_TYPE_FIXED`. Requires `spec->compiler.degree` to be finalized
// before calling, as hinge limits are scaled according to its angle unit.
// Sets `joint->ref` to `0`, assuming `child_body` is placed at the `q = 0`
// pose. Callers placing `child_body` at a non-zero `raw_value` must update
// `joint->ref` accordingly (in the spec's angle unit).
absl::StatusOr<mjsJoint* absl_nullable> AddJointToBody(
    mjSpec* absl_nonnull spec, mjsBody* absl_nonnull child_body,
    const intrinsic_proto::world::KinematicsComponent& kinematics,
    const JointProperties& properties);

}  // namespace mjspec
}  // namespace intrinsic

#endif  // INTRINSIC_SCENE_MJSPEC_JOINT_TO_MJSPEC_H_
