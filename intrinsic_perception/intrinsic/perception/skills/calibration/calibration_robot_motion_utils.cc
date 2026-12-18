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

#include "intrinsic/perception/skills/calibration/calibration_robot_motion_utils.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/algorithm/container.h"
#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/cord.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/icon/proto/eigen_conversion.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/utils/arm_utils.h"
#include "intrinsic/kinematics/types/cartesian_limits.h"
#include "intrinsic/logging/proto/context.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/motion_planning/motion_planner_client.h"
#include "intrinsic/motion_planning/proto/v1/geometric_constraints.pb.h"
#include "intrinsic/motion_planning/proto/v1/motion_planning_error.pb.h"
#include "intrinsic/motion_planning/proto/v1/motion_specification.pb.h"
#include "intrinsic/motion_planning/service/motion_planner_service_asset_utils.h"
#include "intrinsic/motion_planning/skills/motion_planning_util.h"
#include "intrinsic/motion_planning/trajectory_execution_utils.h"
#include "intrinsic/skills/cc/skill_canceller.h"
#include "intrinsic/util/eigen.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/frame.h"
#include "intrinsic/world/proto/collision_settings.pb.h"

namespace intrinsic {
namespace skills {
namespace {

bool IsInitialStateError(
    const intrinsic_proto::motion_planning::v1::MotionPlanningError& error) {
  using intrinsic_proto::motion_planning::v1::ErrorContext;
  if (error.has_collision_error()) {
    const auto ctx = error.collision_error().error_context();
    return ctx == ErrorContext::INITIAL_STATE_COLLISION ||
           ctx == ErrorContext::TRAJECTORY_PLANNING_INITIAL_STATE_COLLISION;
  }
  if (error.has_joint_limit_error()) {
    return error.joint_limit_error().error_context() ==
           ErrorContext::INITIAL_CONF_VALIDATION;
  }
  return false;
}

bool IsCollisionOrUnreachable(
    const intrinsic_proto::motion_planning::v1::MotionPlanningError& error) {
  if (IsInitialStateError(error)) {
    return false;
  }
  if (error.has_collision_error() || error.has_joint_limit_error() ||
      error.has_fine_path_ik_error() ||
      error.has_linear_cartesian_path_planning_error()) {
    return true;
  }
  if (error.has_ik_error()) {
    using intrinsic_proto::motion_planning::v1::ErrorContext;
    const auto ctx = error.ik_error().error_context();
    return ctx == ErrorContext::IK_COLLISION ||
           ctx == ErrorContext::IK_NO_SOLUTIONS_FOUND ||
           ctx == ErrorContext::IK_NO_SOLUTIONS_FOUND_W_COLLISION_CHECKING;
  }
  return false;
}

// Classifies an error returned directly by `MotionPlannerClient::ComputeIk` or
// `PlanTrajectory`. Returns true only for pose-specific collision, joint-limit,
// or unreachable planning failures (excluding initial-state, cancellation,
// transport, and auth errors). When `allow_bare_timeout_or_not_found` is true
// (used for `PlanTrajectory`), bare `DEADLINE_EXCEEDED` / `NOT_FOUND` statuses
// without a motion planning payload are treated as skippable.
bool IsSkippablePlanningError(const absl::Status& status,
                              bool allow_bare_timeout_or_not_found) {
  if (status.ok()) {
    return false;
  }
  if (absl::IsCancelled(status) || absl::IsUnavailable(status) ||
      absl::IsPermissionDenied(status) || absl::IsUnauthenticated(status)) {
    return false;
  }
  bool has_motion_error_payload = false;
  bool has_initial_state_error = false;
  bool has_unreachable_error = false;
  status.ForEachPayload([&](absl::string_view type_url,
                            const absl::Cord& payload) {
    if (absl::StrContains(type_url, "MotionPipelineError")) {
      has_motion_error_payload = true;
      intrinsic_proto::motion_planning::v1::MotionPipelineError err;
      if (err.ParseFromCord(payload)) {
        if (absl::c_any_of(err.motion_planning_error(), IsInitialStateError)) {
          has_initial_state_error = true;
        }
        if (absl::c_any_of(err.motion_planning_error(),
                           IsCollisionOrUnreachable)) {
          has_unreachable_error = true;
        }
      }
    } else if (absl::StrContains(type_url, "MotionPlanningError")) {
      has_motion_error_payload = true;
      intrinsic_proto::motion_planning::v1::MotionPlanningError err;
      if (err.ParseFromCord(payload)) {
        if (IsInitialStateError(err)) {
          has_initial_state_error = true;
        } else if (IsCollisionOrUnreachable(err)) {
          has_unreachable_error = true;
        }
      }
    }
  });
  if (has_motion_error_payload) {
    return !has_initial_state_error && has_unreachable_error;
  }
  return allow_bare_timeout_or_not_found &&
         (absl::IsDeadlineExceeded(status) || absl::IsNotFound(status));
}

struct PreparedMotion {
  intrinsic_proto::motion_planning::v1::RobotSpecification robot_specification;
  intrinsic_proto::motion_planning::v1::MotionSpecification motion_specs;
};

// Per-move SkillCanceller adapter that isolates `ExecuteJointTrajectory`'s
// `StopWait()` call from the shared skill canceller. `SkillCancellationManager`
// latches `stop_wait_` permanently on `StopWait()`, which would otherwise cause
// subsequent moves' cancellation watcher threads to return immediately without
// listening for cancellation.
//
// TODO: Fix reusable `Wait()`/`StopWait()` directly in
// `SkillCancellationManager` (both C++ and Python, handling `StopWait()` racing
// before `Wait()` starts) so multi-move callers can drop this local 10 ms
// polling adapter (which also leaves `RegisterCallback` unimplemented).
class PerMoveSkillCanceller final : public SkillCanceller {
 public:
  explicit PerMoveSkillCanceller(SkillCanceller& parent) : parent_(parent) {}

  bool cancelled() const override { return parent_.cancelled(); }

  void Ready() override { parent_.Ready(); }

  absl::Status RegisterCallback(
      absl::AnyInvocable<absl::Status() const> /*callback*/) override {
    return absl::UnimplementedError(
        "PerMoveSkillCanceller does not support RegisterCallback.");
  }

  bool Wait(absl::Duration timeout) override {
    constexpr absl::Duration kPollInterval = absl::Milliseconds(10);
    const absl::Time deadline = (timeout == absl::InfiniteDuration())
                                    ? absl::InfiniteFuture()
                                    : absl::Now() + timeout;
    while (true) {
      if (parent_.cancelled()) {
        return true;
      }
      const absl::Duration remaining = deadline - absl::Now();
      if (remaining <= absl::ZeroDuration()) {
        return parent_.cancelled();
      }
      {
        absl::MutexLock lock(mutex_);
        if (stopped_ ||
            mutex_.AwaitWithTimeout(absl::Condition(&stopped_),
                                    std::min(remaining, kPollInterval))) {
          break;
        }
      }
    }
    return parent_.cancelled();
  }

  void StopWait() override {
    absl::MutexLock lock(mutex_);
    stopped_ = true;
  }

 private:
  SkillCanceller& parent_;
  absl::Mutex mutex_;
  bool stopped_ ABSL_GUARDED_BY(mutex_) = false;
};

absl::StatusOr<PreparedMotion> PrepareMotion(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context) {
  // 1. Get the starting joint configuration to use. Prefer the last commanded
  // position from ICON if available, otherwise use the sensed position.
  icon::Client icon_client(config.icon_channel);
  INTR_ASSIGN_OR_RETURN(
      const intrinsic_proto::icon::PartStatus part_status,
      icon_client.GetSinglePartStatus(config.arm_part_info.name));
  const eigenmath::VectorXd starting_configuration =
      icon::GetCommandedOrSensedJointPosition(part_status);

  // 2. Update the world with the starting joint configuration.
  world::ObjectWorldClient& world = context.object_world();
  INTR_RETURN_IF_ERROR(
      world.UpdateJointPositions(config.robot, starting_configuration));

  // 3. Update the world with correct joint limits and cartesian limits for this
  // robot.
  INTR_ASSIGN_OR_RETURN(const auto robot_config, icon_client.GetConfig());
  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::icon::GenericPartConfig part_config,
      robot_config.GetGenericPartConfig(config.arm_part_info.name));
  if (!part_config.has_joint_limits_config()) {
    return absl::FailedPreconditionError(
        absl::StrCat("Part '", config.arm_part_info.name,
                     "' does not have JointLimits config."));
  }
  INTR_ASSIGN_OR_RETURN(
      intrinsic::JointLimits application_limits,
      FromProto(part_config.joint_limits_config().application_limits()));
  INTR_ASSIGN_OR_RETURN(
      intrinsic::JointLimits system_limits,
      FromProto(part_config.joint_limits_config().system_limits()));
  INTR_ASSIGN_OR_RETURN(
      const intrinsic::CartesianLimits default_cartesian_limits,
      intrinsic::icon::FromProto(
          part_config.cartesian_limits_config().default_cartesian_limits()));

  INTR_RETURN_IF_ERROR(world.UpdateJointLimits(
      config.robot, intrinsic::JointLimitsXd::Create(application_limits),
      intrinsic::JointLimitsXd::Create(system_limits)));
  INTR_RETURN_IF_ERROR(
      world.UpdateCartesianLimits(config.robot, default_cartesian_limits));

  // 4. Build the MotionSpecification directly.
  PreparedMotion prepared;
  intrinsic_proto::motion_planning::v1::MotionSegment* segment =
      prepared.motion_specs.add_motion_segments();

  segment->mutable_collision_settings()->set_disable_collision_checking(
      config.disable_collision_checking);

  if (!waypoint.has_joint_position() && !waypoint.has_cartesian_pose()) {
    return absl::InvalidArgumentError(
        "Unsupported geometric constraint in waypoint: expected joint_position "
        "or cartesian_pose.");
  }

  *segment->mutable_target() = waypoint;
  if (segment->target().has_cartesian_pose()) {
    auto& cartesian_pose = *segment->mutable_target()->mutable_cartesian_pose();
    if (!cartesian_pose.has_moving_frame()) {
      *cartesian_pose.mutable_moving_frame() = default_tool;
    }
    if (!cartesian_pose.has_target_frame()) {
      *cartesian_pose.mutable_target_frame() = default_frame;
    }
    INTR_RETURN_IF_ERROR(
        world.GetTransformNode(cartesian_pose.moving_frame()).status());
    INTR_RETURN_IF_ERROR(
        world.GetTransformNode(cartesian_pose.target_frame()).status());
  }

  if (config.motion_type == intrinsic_proto::skills::MOTION_TYPE_JOINT) {
    segment->set_motion_type(
        intrinsic_proto::motion_planning::v1::MotionSegment::JOINT);
  } else if (config.motion_type ==
             intrinsic_proto::skills::MOTION_TYPE_LINEAR) {
    segment->set_motion_type(
        intrinsic_proto::motion_planning::v1::MotionSegment::LINEAR);
  }

  prepared.robot_specification =
      ::intrinsic::motion_planning::CreateRobotSpecification(
          config.robot, starting_configuration);
  return prepared;
}

struct PlanAndExecuteResult {
  absl::Status status;
  bool skippable_planning_failure = false;
  bool execution_started = false;
};

PlanAndExecuteResult PlanAndExecuteMotion(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context) {
  LOG(INFO) << "Executing robot move.";

  absl::StatusOr<PreparedMotion> prepared =
      PrepareMotion(waypoint, default_tool, default_frame, config, context);
  if (!prepared.ok()) {
    return {.status = std::move(prepared).status()};
  }

  // 5. Plan the trajectory.
  motion_planning::MotionPlannerClient::MotionPlanningOptions planning_options;
  absl::StatusOr<motion_planning::MotionPlannerClient::PlanTrajectoryResult>
      trajectory_result = config.motion_planner.PlanTrajectory(
          prepared->robot_specification, prepared->motion_specs,
          planning_options, "skills.CalibrationRobotMotion",
          context.logging_context().data_logger_context);
  if (!trajectory_result.ok()) {
    const bool skippable = IsSkippablePlanningError(
        trajectory_result.status(), /*allow_bare_timeout_or_not_found=*/true);
    return {
        .status = std::move(trajectory_result).status(),
        .skippable_planning_failure = skippable,
    };
  }

  if (trajectory_result->trajectory.state_size() == 0) {
    LOG(INFO) << "Trajectory is empty. We already reached desired position.";
    return {.status = absl::OkStatus()};
  }

  // 6. Execute the trajectory using a per-move canceller so `StopWait()` on
  // move completion does not disable cancellation for subsequent moves.
  LOG(INFO) << "Starting execution on the robot.";
  constexpr double kDefaultSettlingTimeoutSeconds = 2.0;
  PerMoveSkillCanceller move_canceller(context.canceller());
  absl::Status exec_status = motion_planning::ExecuteJointTrajectory(
      context.logging_context().data_logger_context, config.icon_channel,
      config.arm_part_info.name, trajectory_result->trajectory,
      kDefaultSettlingTimeoutSeconds,
      /*use_is_settled_as_condition=*/true, move_canceller,
      /*move_until_signal_params=*/std::nullopt,
      /*stopped_on_signal=*/
      nullptr

      ,
      trajectory_result->motion_events

  );
  return {
      .status = std::move(exec_status),
      .skippable_planning_failure = false,
      .execution_started = true,
  };
}

PlanAndExecuteResult ExecuteWaypointMove(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context) {
  if (context.canceller().cancelled()) {
    return {.status = absl::CancelledError("Motion was cancelled.")};
  }

  PlanAndExecuteResult result = PlanAndExecuteMotion(
      waypoint, default_tool, default_frame, config, context);
  if (result.status.ok()) {
    if (result.execution_started) {
      // TODO(b/261987487)
      LOG(INFO) << "Waiting for one second to let robot motions settle down...";
      absl::SleepFor(absl::Seconds(1));

      // We need to sense the robot pose again, because the robot's pose might
      // be stale in the world: b/208233733.
      result.status = UpdateRobotJointPositions(config, context.object_world());
    }
    return result;
  }

  // On failure, skip the 1s settling sleep and preserve the primary failure
  // status. If motion execution actually started, do a best-effort world sync
  // so the object world reflects where the robot stopped.
  if (result.execution_started) {
    if (absl::Status update_status =
            UpdateRobotJointPositions(config, context.object_world());
        !update_status.ok()) {
      LOG(WARNING)
          << "Failed to update robot joint positions after failed move: "
          << update_status;
    }
  }
  return result;
}

absl::StatusOr<CalibrationRobotSetup> BuildCalibrationRobotSetup(
    motion_planning::MotionPlannerClient planner,
    icon::IconResolvedDependency icon_dep,
    const intrinsic_proto::world::ObjectReference& arm_part,
    world::ObjectWorldClient& world) {
  INTR_ASSIGN_OR_RETURN(
      icon::PositionPartWithObject part_with_object,
      icon_dep.GetPositionPartAndKinematicObject(world, arm_part));
  const world::KinematicObject& robot = part_with_object.kinematic_object;
  INTR_ASSIGN_OR_RETURN(const world::Frame flange,
                        robot.GetSingleIsoFlangeFrame());

  icon::Client icon_client(icon_dep.channel);
  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::icon::PartStatus part_status,
      icon_client.GetSinglePartStatus(part_with_object.part_name));
  const eigenmath::VectorXd start_joints =
      icon::GetCommandedOrSensedJointPosition(part_status);

  INTR_RETURN_IF_ERROR(world.UpdateJointPositions(robot, start_joints));
  INTR_ASSIGN_OR_RETURN(const Pose3d base_t_flange_initial,
                        world.GetTransform(robot, flange));

  intrinsic_proto::motion_planning::v1::GeometricConstraint waypoint_initial;
  VectorXdToRepeatedDouble(
      start_joints,
      waypoint_initial.mutable_joint_position()->mutable_joints());

  return CalibrationRobotSetup{
      .robot = robot,
      .flange = flange,
      .arm_part_info =
          ArmPartInformation{
              .name = part_with_object.part_name,
              .object = robot.ObjectReference(),
          },
      .icon_channel = std::move(icon_dep.channel),
      .motion_planner = std::move(planner),
      .start_joints = start_joints,
      .base_t_flange_initial = base_t_flange_initial,
      .waypoint_initial = std::move(waypoint_initial),
  };
}

}  // namespace

absl::StatusOr<CalibrationRobotSetup> InitializeCalibrationRobot(
    const intrinsic_proto::assets::v1::ResolvedDependency& robot_dependency,
    const intrinsic_proto::world::ObjectReference& arm_part,
    const intrinsic_proto::assets::v1::ResolvedDependency&
        motion_planner_service,
    ExecuteContext& context) {
  world::ObjectWorldClient& world = context.object_world();

  INTR_ASSIGN_OR_RETURN(motion_planning::MotionPlannerClient planner,
                        GetMotionPlannerServiceAssetClient(
                            world.GetWorldID(), motion_planner_service));

  // Connect to ICON directly because the world joint state may be stale.
  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_dep,
      icon::ConnectToIconResolvedDependency(robot_dependency));
  return BuildCalibrationRobotSetup(std::move(planner), std::move(icon_dep),
                                    arm_part, world);
}

absl::StatusOr<CalibrationRobotSetup> InitializeCalibrationRobot(
    const intrinsic_proto::assets::v1::ResolvedDependency& robot_dependency,
    const intrinsic_proto::world::ObjectReference& arm_part,
    const intrinsic_proto::assets::v1::ResolvedDependency&
        motion_planner_service,
    ExecuteContext& context,
    const assets::dependencies::ChannelFactory& channel_factory) {
  world::ObjectWorldClient& world = context.object_world();

  INTR_ASSIGN_OR_RETURN(
      motion_planning::MotionPlannerClient planner,
      GetMotionPlannerServiceAssetClient(
          world.GetWorldID(), motion_planner_service, channel_factory));

  // Connect to ICON directly because the world joint state may be stale.
  INTR_ASSIGN_OR_RETURN(
      icon::IconResolvedDependency icon_dep,
      icon::ConnectToIconResolvedDependency(robot_dependency, channel_factory));
  return BuildCalibrationRobotSetup(std::move(planner), std::move(icon_dep),
                                    arm_part, world);
}

absl::StatusOr<std::optional<eigenmath::VectorXd>>
ComputeReachableJointSolution(const Pose3d& base_t_flange,
                              motion_planning::MotionPlannerClient& planner,
                              const world::KinematicObject& robot,
                              bool ensure_same_branch_ik,
                              absl::string_view planning_log_tag,
                              bool disable_collision_checking) {
  intrinsic_proto::world::CollisionSettings collision_settings;
  collision_settings.set_disable_collision_checking(disable_collision_checking);
  intrinsic_proto::motion_planning::CartesianMotionTarget target;
  *target.mutable_frame() = robot.TransformNodeReference();
  INTR_ASSIGN_OR_RETURN(const world::Frame flange,
                        robot.GetSingleIsoFlangeFrame());
  *target.mutable_tool() = flange.TransformNodeReference();
  *target.mutable_offset() = ToProto(base_t_flange);

  auto ik_result =
      planner.ComputeIk(robot, target,
                        {.collision_settings = collision_settings,
                         .ensure_same_branch = ensure_same_branch_ik});
  if (!ik_result.ok()) {
    if (IsSkippablePlanningError(ik_result.status(),
                                 /*allow_bare_timeout_or_not_found=*/false)) {
      return std::nullopt;
    }
    return std::move(ik_result).status();
  }
  if (ik_result->solutions.empty()) {
    return std::nullopt;
  }

  auto robot_spec = motion_planning::CreateRobotSpecification(
      robot, /*start_configuration=*/std::nullopt);
  intrinsic_proto::motion_planning::v1::MotionSpecification motion_spec;
  auto* seg = motion_spec.add_motion_segments();
  seg->mutable_collision_settings()->set_disable_collision_checking(
      disable_collision_checking);
  *seg->mutable_target()->mutable_joint_position() =
      icon::ToJointVecProto(ik_result->solutions[0]);
  const auto limits = icon::ToProto(CartesianLimits::Unlimited());
  seg->mutable_cartesian_limits()->set_max_rotational_acceleration(
      limits.max_rotational_acceleration());
  seg->mutable_cartesian_limits()->set_max_rotational_velocity(
      limits.max_rotational_velocity());
  seg->mutable_cartesian_limits()->set_max_translational_velocity(
      limits.max_translational_velocity().at(0));
  seg->mutable_cartesian_limits()->set_max_translational_acceleration(
      limits.max_translational_acceleration().at(0));

  absl::Status plan_status =
      planner
          .PlanTrajectory(robot_spec, motion_spec,
                          {.path_planning_time_out = 10.0},
                          std::string(planning_log_tag))
          .status();
  if (!plan_status.ok()) {
    if (IsSkippablePlanningError(plan_status,
                                 /*allow_bare_timeout_or_not_found=*/true)) {
      return std::nullopt;
    }
    return plan_status;
  }
  return ik_result->solutions[0];
}

absl::Status UpdateRobotJointPositions(
    const CalibrationRobotMotionConfig& config,
    world::ObjectWorldClient& world) {
  icon::Client icon_client(config.icon_channel);
  INTR_ASSIGN_OR_RETURN(
      intrinsic_proto::icon::PartStatus part_status,
      icon_client.GetSinglePartStatus(config.arm_part_info.name));
  const eigenmath::VectorXd joint_values =
      icon::GetSensedJointPosition(part_status);
  return world.UpdateJointPositions(config.robot, joint_values);
}

absl::Status MoveToWaypoint(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context) {
  return ExecuteWaypointMove(waypoint, default_tool, default_frame, config,
                             context)
      .status;
}

absl::StatusOr<MoveOutcome> TryMoveToWaypoint(
    const intrinsic_proto::motion_planning::v1::GeometricConstraint& waypoint,
    const intrinsic_proto::world::TransformNodeReference& default_tool,
    const intrinsic_proto::world::TransformNodeReference& default_frame,
    const CalibrationRobotMotionConfig& config, ExecuteContext& context) {
  PlanAndExecuteResult result = ExecuteWaypointMove(
      waypoint, default_tool, default_frame, config, context);
  if (result.status.ok()) {
    return MoveOutcome{.reached = true};
  }
  if (result.skippable_planning_failure) {
    return MoveOutcome{
        .reached = false,
        .skip_status_code = result.status.code(),
        .skip_reason = result.status.ToString(),
    };
  }
  return std::move(result).status;
}

}  // namespace skills
}  // namespace intrinsic
