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

#ifndef INTRINSIC_PERCEPTION_SKILLS_CALIBRATION_CALIBRATION_ROBOT_MOTION_UTILS_H_
#define INTRINSIC_PERCEPTION_SKILLS_CALIBRATION_CALIBRATION_ROBOT_MOTION_UTILS_H_

#include <memory>
#include <optional>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/skills/util/position_part_util.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/motion_planning/motion_planner_client.h"
#include "intrinsic/motion_planning/proto/v1/geometric_constraints.pb.h"
#include "intrinsic/perception/skills/calibration/collect_calibration_data.pb.h"
#include "intrinsic/skills/cc/execute_context.h"
#include "intrinsic/util/grpc/channel_interface.h"
#include "intrinsic/world/objects/frame.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"

namespace intrinsic {
namespace skills {

struct CalibrationRobotMotionConfig {
  world::KinematicObject robot;
  bool disable_collision_checking;
  intrinsic_proto::skills::MotionType motion_type;
  ArmPartInformation arm_part_info;
  std::shared_ptr<ChannelInterface> icon_channel;
  motion_planning::MotionPlannerClient& motion_planner;
};

// Initialized robot, ICON channel, motion planner client, and starting pose
// state shared across calibration skills.
//
// Because `MakeMotionConfig()` binds a reference to `motion_planner`, this
// struct must outlive any derived `CalibrationRobotMotionConfig`.
struct CalibrationRobotSetup {
  world::KinematicObject robot;
  world::Frame flange;
  ArmPartInformation arm_part_info;
  std::shared_ptr<ChannelInterface> icon_channel;
  motion_planning::MotionPlannerClient motion_planner;
  eigenmath::VectorXd start_joints;
  Pose3d base_t_flange_initial;
  intrinsic_proto::motion_planning::v1::GeometricConstraint waypoint_initial;

  // Builds a `CalibrationRobotMotionConfig` from this setup. The returned
  // config borrows `motion_planner`, so this setup must outlive it.
  [[nodiscard]] CalibrationRobotMotionConfig MakeMotionConfig(
      bool disable_collision_checking,
      intrinsic_proto::skills::MotionType motion_type) & {
    return CalibrationRobotMotionConfig{
        .robot = robot,
        .disable_collision_checking = disable_collision_checking,
        .motion_type = motion_type,
        .arm_part_info = arm_part_info,
        .icon_channel = icon_channel,
        .motion_planner = motion_planner,
    };
  }
  CalibrationRobotMotionConfig MakeMotionConfig(
      bool, intrinsic_proto::skills::MotionType) && = delete;
};

// Outcome of `TryMoveToWaypoint` when planning/execution did not encounter a
// fatal error.
struct MoveOutcome {
  bool reached = false;
  // Populated when `reached == false` with the pose-specific planning failure
  // status code and reason.
  absl::StatusCode skip_status_code = absl::StatusCode::kOk;
  std::string skip_reason;
};

// Connects to the robot's ICON server and the MotionPlannerService asset,
// reads the robot's current joint positions (preferring last commanded, falling
// back to sensed), syncs them to the object world, and captures the initial
// flange pose and return waypoint.
//
// Equivalent to calling the overload below with the default ICON and
// MotionPlannerService channel factories.
absl::StatusOr<CalibrationRobotSetup> InitializeCalibrationRobot(
    const intrinsic_proto::assets::v1::ResolvedDependency& robot_dependency,
    const intrinsic_proto::world::ObjectReference& arm_part,
    const intrinsic_proto::assets::v1::ResolvedDependency&
        motion_planner_service,
    ExecuteContext& context);

// Same as above, but connects to both ICON and MotionPlannerService via
// `channel_factory`. Custom factories should configure their channels with
// `connect::UnlimitedMessageSizeGrpcChannelArgs()`.
absl::StatusOr<CalibrationRobotSetup> InitializeCalibrationRobot(
    const intrinsic_proto::assets::v1::ResolvedDependency& robot_dependency,
    const intrinsic_proto::world::ObjectReference& arm_part,
    const intrinsic_proto::assets::v1::ResolvedDependency&
        motion_planner_service,
    ExecuteContext& context,
    const assets::dependencies::ChannelFactory& channel_factory);

// Computes an IK joint solution for `base_t_flange` and verifies that a
// trajectory can be planned to it, honoring `disable_collision_checking`.
//
// Returns `std::nullopt` for pose-specific unreachable, joint-limit, or
// collision planning failures (excluding initial-state errors), and returns a
// non-OK status for fatal/system/initial-state errors.
absl::StatusOr<std::optional<eigenmath::VectorXd>>
ComputeReachableJointSolution(
    const Pose3d& base_t_flange, motion_planning::MotionPlannerClient& planner,
    const world::KinematicObject& robot, bool ensure_same_branch_ik,
    absl::string_view planning_log_tag =
        "skills.Calibration/ComputeReachableJointSolution",
    bool disable_collision_checking = false);

absl::Status UpdateRobotJointPositions(
    const CalibrationRobotMotionConfig& config,
    world::ObjectWorldClient& world);

// Plans and executes a move to `waypoint`, waiting for the robot to settle and
// syncing the object world joint positions when motion is executed. Returns any
// planning or execution failure as a non-OK status.
absl::Status MoveToWaypoint(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context);

// Plans and executes a move to `waypoint`, distinguishing pose-specific
// planning failures from fatal errors. Returns `{.reached = false,
// .skip_reason = ...}` when `waypoint` is unreachable or in collision, and a
// non-OK status on fatal errors (cancellation, ICON/controller errors,
// initial-state collision, execution/settling failures, etc.).
absl::StatusOr<MoveOutcome> TryMoveToWaypoint(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context);

}  // namespace skills
}  // namespace intrinsic

#endif  // INTRINSIC_PERCEPTION_SKILLS_CALIBRATION_CALIBRATION_ROBOT_MOTION_UTILS_H_
