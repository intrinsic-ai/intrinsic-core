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

#ifndef INTRINSIC_SIMULATION_GAZEBO_PLUGINS_GRIPPERS_PID_JOINT_UTIL_H_
#define INTRINSIC_SIMULATION_GAZEBO_PLUGINS_GRIPPERS_PID_JOINT_UTIL_H_

#include <numbers>
#include <string>
#include <vector>

#include "absl/container/flat_hash_set.h"
#include "absl/status/statusor.h"
#include "gz/math/PID.hh"
#include "gz/sim/Entity.hh"
#include "gz/sim/EntityComponentManager.hh"
#include "sdf/Element.hh"

namespace intrinsic {
namespace simulation {

// The closed loop frequency used to compute PID position control gains for a
// joint if no gains are specified in the SDF (15 Hz -> ~94.25 rad/s).
constexpr double kTargetPIDJointPositionClosedLoopFreqHz = 15.0;
constexpr double kTargetPIDJointPositionClosedLoopFreqRadPerSec =
    2.0 * std::numbers::pi * kTargetPIDJointPositionClosedLoopFreqHz;

// Maximum allowed product of target closed-loop frequency (rad/s) and physics
// step size (s) to keep explicit PD control numerically stable at lower physics
// update rates (e.g., 100 Hz -> 20 rad/s, 500 Hz -> ~94.25 rad/s).
constexpr double kMaxPIDClosedLoopFreqDtProduct = 0.2;

// A joint entity and a pid that helps control the joint.
struct PIDJoint {
  ::gz::sim::Entity joint_entity;
  ::gz::math::PID pid;
  std::string joint_name;
  // True if kp/kd were auto-computed (neither was specified in SDF) and should
  // be recomputed when dynamically attached links or step size change.
  bool auto_compute_gains = false;
};

// Computes the target closed-loop frequency (rad/s), capped by
// `kMaxPIDClosedLoopFreqDtProduct / dt_sec` when `dt_sec > 0`.
double ComputeTargetClosedLoopFreq(double dt_sec);

// Computes stable PD gains for `joint_entity`, including the mass/inertia of
// any links rigidly attached to the joint's child link via fixed `<joint>`s or
// DetachableJoint components (excluding any joints in `exclude_joints`). When
// `dt_sec > 0`, caps the target closed-loop frequency for numerical stability.
absl::StatusOr<::gz::math::PID> ComputeDynamicStablePID(
    ::gz::sim::Entity joint_entity,
    const ::gz::sim::EntityComponentManager& ecm, double dt_sec = 0.0,
    const absl::flat_hash_set<::gz::sim::Entity>& exclude_joints = {});

// Get PID controlled joints from a model entity and SDF plugin XML element.
//
// The <plugin> element should be a child of the <model> element. Only joints
// mentioned in the plugin XML are considered PID controlled.
absl::StatusOr<std::vector<PIDJoint>> GetPIDJoints(
    const ::gz::sim::Entity& entity, const ::sdf::Element* sdf_element,
    ::gz::sim::EntityComponentManager& ecm);

}  // namespace simulation
}  // namespace intrinsic

#endif  // INTRINSIC_SIMULATION_GAZEBO_PLUGINS_GRIPPERS_PID_JOINT_UTIL_H_
