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

#include "intrinsic/icon/control/actions/trajectory_admittance_action.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/strings/string_view.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/actions/action_utils.h"
#include "intrinsic/icon/actions/cartesian_impedance_parameters.h"
#include "intrinsic/icon/actions/trajectory_admittance_action.pb.h"
#include "intrinsic/icon/actions/trajectory_admittance_info.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/control/action_factory_context.h"
#include "intrinsic/icon/control/actions/admittance_state_variables.h"
#include "intrinsic/icon/control/algorithms/admittance_controller_factory.h"
#include "intrinsic/icon/control/algorithms/admittance_controller_interface.h"
#include "intrinsic/icon/control/algorithms/cartesian_impedance_commons.h"
#include "intrinsic/icon/control/algorithms/cartesian_impedance_trajectory.h"
#include "intrinsic/icon/control/algorithms/distance_tracker.h"
#include "intrinsic/icon/control/algorithms/is_settled_criterion.h"
#include "intrinsic/icon/control/algorithms/lissajous_search_pattern_generator.h"
#include "intrinsic/icon/control/joint_position_command.h"
#include "intrinsic/icon/control/parts/feature_interfaces.h"
#include "intrinsic/icon/control/slot_types.h"
#include "intrinsic/icon/proto/generic_part_config.pb.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/fixed_str_cat.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/chain.h"
#include "intrinsic/kinematics/elements.h"
#include "intrinsic/kinematics/ik/inverse_kinematics_interface.h"
#include "intrinsic/kinematics/ik_solvers/ik_solver_utils.h"
#include "intrinsic/kinematics/proto/kinematics_conversion.h"
#include "intrinsic/kinematics/skeleton.h"
#include "intrinsic/kinematics/state.h"
#include "intrinsic/kinematics/types/cart_state.h"
#include "intrinsic/kinematics/types/joint_state.h"
#include "intrinsic/kinematics/types/to_fixed_string.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/twist.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon {

namespace {

constexpr double kDoubleEqThreshold = 1.0e-14;
constexpr double kTooLargeMeasurement = 1e6;

}  // namespace

TrajectoryAdmittanceAction::TrajectoryAdmittanceAction(
    RealtimeSlotId arm_slot_id, RealtimeSlotId ft_slot_id,
    kinematics::ElementId tip_id, size_t njoints, double icon_frequency_hz,
    int num_controller_substeps_per_icon_cycle,
    cartesian_impedance::AlgorithmConfiguration algorithm_config,
    cartesian_impedance::Constraints constraints,
    cartesian_impedance::StateVariableConfiguration state_variable_config,
    std::unique_ptr<CartesianImpedanceTrajectoryInterface>
        cartesian_impedance_trajectory,
    std::unique_ptr<NullspaceTrajectoryInterface> nullspace_trajectory,
    std::unique_ptr<AdmittanceControllerInterface> controller,
    std::unique_ptr<MaximumTranslationalDistanceTracker> distance_tracker,
    std::unique_ptr<IsSettledCriterion> is_settled_criterion)
    : arm_slot_id_(arm_slot_id),
      ft_slot_id_(ft_slot_id),
      njoints_(njoints),
      controller_(std::move(controller)),
      cartesian_impedance_trajectory_(
          std::move(cartesian_impedance_trajectory)),
      nullspace_trajectory_(std::move(nullspace_trajectory)),
      tip_id_(tip_id),
      constraints_(constraints),
      state_variable_config_(state_variable_config),
      icon_frequency_hz_(icon_frequency_hz),
      num_controller_substeps_per_icon_cycle_(
          num_controller_substeps_per_icon_cycle),
      distance_tracker_(std::move(distance_tracker)),
      is_settled_criterion_(std::move(is_settled_criterion)) {
  controller_->SetAlgorithmConfiguration(algorithm_config);
}

/*static*/
absl::StatusOr<std::unique_ptr<TrajectoryAdmittanceAction>>
TrajectoryAdmittanceAction::Create(
    const TrajectoryAdmittanceInfo::FixedParams& params_proto,
    ActionFactoryContext& context) {
  INTR_ASSIGN_OR_RETURN(
      SlotInfo arm_info,
      context.GetSlotInfo(TrajectoryAdmittanceInfo::kArmSlotName));
  INTR_ASSIGN_OR_RETURN(
      SlotInfo ft_info,
      context.GetSlotInfo(TrajectoryAdmittanceInfo::kForceTorqueSlotName));
  intrinsic_proto::icon::GenericPartConfig config =
      arm_info.config.generic_config();
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<intrinsic::kinematics::Skeleton> skeleton,
      intrinsic::kinematics::FromProto(
          config.manipulator_kinematics_config().skeleton()));
  INTR_ASSIGN_OR_RETURN(kinematics::Chain non_branching_chain,
                        kinematics::ExtractNonBranchingChain(*skeleton));

  INTR_RETURN_IF_ERROR(
      (context.AddStreamingOutputConverter<
          cartesian_impedance::AdmittanceActionStreamingOutputStatus,
          TrajectoryAdmittanceInfo::StreamingOutput>(
          cartesian_impedance::ToStreamingOutputStatusProto)));

  size_t njoints = config.joint_position_config().num_joints();
  if (non_branching_chain.GetNumberDegreesOfFreedom() != njoints) {
    return FailedPreconditionErrorBuilder()
           << "Inconsistent number of joints, limits has " << njoints
           << ", kinematics has "
           << non_branching_chain.GetNumberDegreesOfFreedom();
  }

  if (config.joint_position_sensor_config().num_joints() != njoints) {
    return FailedPreconditionError(
        "Inconsistent number of joints in joint position sensor.");
  }

  if (config.joint_velocity_estimator_config().num_joints() != njoints) {
    return FailedPreconditionError(
        "Inconsistent number of joints in velocity estimator.");
  }

  // A hard-coded heuristic to determine the number of controller substeps
  // executed during one ICON control cycle.
  const double kMinAdmittanceControllerFrequencyHz = 1000.0;

  const double icon_frequency_hz = context.ServerConfig().frequency_hz();
  const int num_controller_substeps_per_icon_cycle =
      std::ceil(kMinAdmittanceControllerFrequencyHz / icon_frequency_hz);
  const double effective_control_frequency_hz =
      num_controller_substeps_per_icon_cycle * icon_frequency_hz;
  LOG(INFO) << "Admittance Controller running with "
               "'num_controller_substeps_per_icon_cycle': "
            << num_controller_substeps_per_icon_cycle
            << " and effective control frequency "
            << effective_control_frequency_hz;

  // Create a matching trajectory impedance generator
  std::unique_ptr<CartesianImpedanceTrajectoryInterface>
      cartesian_impedance_trajectory = nullptr;

  switch (params_proto.cartesian_impedance_trajectory_generators_case()) {
    case TrajectoryAdmittanceInfo::FixedParams::
        CartesianImpedanceTrajectoryGeneratorsCase::kConstantCartesianTarget: {
      INTR_ASSIGN_OR_RETURN(cartesian_impedance_trajectory,
                            ConstantCartesianImpedance::Create(
                                params_proto.constant_cartesian_target()));
      break;
    }
    case TrajectoryAdmittanceInfo::FixedParams::
        CartesianImpedanceTrajectoryGeneratorsCase::kLissajousSearchPattern: {
      INTR_ASSIGN_OR_RETURN(
          LissajousImpedanceSearchPattern::InputParameters lissajous_params,
          LissajousImpedanceSearchPattern::FromProto(
              params_proto.lissajous_search_pattern()));
      INTR_ASSIGN_OR_RETURN(
          cartesian_impedance_trajectory,
          LissajousImpedanceSearchPattern::Create(
              lissajous_params, effective_control_frequency_hz));
      break;
    }
    default: {
      return FailedPreconditionError(
          "CartesianImpedanceTrajectoryGenerator must be set.");
    }
  }

  // Create a nullspace target generator - currently, only the constant
  // nullspace target is supported.
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<NullspaceTrajectoryInterface> nullspace_trajectory,
      ConstantNullspaceTarget::Create(
          params_proto.constant_nullspace_target()));

  INTR_ASSIGN_OR_RETURN(cartesian_impedance::StateVariableConfiguration
                            state_variable_configuration,
                        FromProto(params_proto.state_variable_configuration()));
  INTR_ASSIGN_OR_RETURN(
      cartesian_impedance::AlgorithmConfiguration algorithm_configuration,
      FromProto(params_proto.algorithm_configuration()));
  INTR_ASSIGN_OR_RETURN(cartesian_impedance::Constraints constraints,
                        FromProto(params_proto.constraints()));

  // Perform non-realtime pre-processing steps on the received parameters, such
  // as definiteness checking and auto-derivation of missing elements.
  INTR_RETURN_IF_ERROR(Preprocess(state_variable_configuration));
  INTR_RETURN_IF_ERROR(Preprocess(algorithm_configuration));

  // The distance tracker is getting called as part of the SenseSubStep() and
  // therefore gets passed the "effective" control frequency instead of the ICON
  // control frequency.
  INTR_ASSIGN_OR_RETURN(
      auto distance_tracker,
      MaximumTranslationalDistanceTracker::Create(
          effective_control_frequency_hz,
          state_variable_configuration.time_window_for_maximum_displacement));

  // The settling criterion is getting called as part of the SenseSubStep() and
  // therefore gets passed the "effective" control frequency instead of the ICON
  // control frequency.
  INTR_ASSIGN_OR_RETURN(
      auto is_settled_criterion,
      IsSettledCriterion::Create(effective_control_frequency_hz,
                                 /*max_uncertainty_threshold=*/0.01));

  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<AdmittanceControllerInterface> controller,
      CreateAdmittanceController(njoints, effective_control_frequency_hz,
                                 constraints));

  // Using WrapUnique and `new` because of private constructor.
  return absl::WrapUnique(new TrajectoryAdmittanceAction(
      arm_info.slot_id, ft_info.slot_id, non_branching_chain.GetTipId(),
      njoints, icon_frequency_hz, num_controller_substeps_per_icon_cycle,
      algorithm_configuration, constraints, state_variable_configuration,
      std::move(cartesian_impedance_trajectory),
      std::move(nullspace_trajectory), std::move(controller),
      std::move(distance_tracker), std::move(is_settled_criterion)));
}

RealtimeStatus TrajectoryAdmittanceAction::OnEnter(OnEnterParameters params)
    INTRINSIC_CHECK_REALTIME_SAFE {
  state_variables_.Reset();
  task_t_tool_start_ = std::nullopt;
  distance_tracker_->Clear();
  // Reset the monotonically latched trajectory phase so re-entering a
  // previously completed action instance starts from phase 0.0 rather than
  // immediately reporting `is_done = true` on the first SenseSubStep() cycle.
  min_trajectory_phase_ = 0.0;

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      (auto [jpos, jvel_estimator, joint_limits, cart_limits, kinematics]),
      (params.slot_map.GetInterfacesForSlot<
          JointPosition, JointVelocityEstimator, JointLimitsInterface,
          CartesianLimitsInterface, ManipulatorKinematics>(arm_slot_id_)));

  INTRINSIC_RT_ASSIGN_OR_RETURN(const kinematics::Chain* chain,
                                kinematics->GetKinematicsChain(tip_id_));

  // Assemble the previously commanded joint state.
  JointStatePVA previously_commanded_joint_state;
  INTRINSIC_RT_RETURN_IF_ERROR(
      previously_commanded_joint_state.SetSize(njoints_));
  previously_commanded_joint_state.position =
      jpos->PreviousPositionSetpoints().position();
  // Set previously commanded velocity feedforward or use sensed velocity in
  // case of unavailability.
  previously_commanded_joint_state.velocity =
      jpos->PreviousPositionSetpoints().velocity_feedforward().value_or(
          jvel_estimator->GetVelocityEstimate().velocity);

  // Set previously commanded acceleration feedforward.
  previously_commanded_joint_state.acceleration =
      jpos->PreviousPositionSetpoints().acceleration_feedforward().value_or(
          eigenmath::VectorNd::Zero(njoints_));

  state_ = kinematics::State(chain);
  INTRINSIC_RT_RETURN_IF_ERROR(
      state_->SetStatePVA(previously_commanded_joint_state));
  INTRINSIC_RT_ASSIGN_OR_RETURN(Pose3d init_base_t_tip,
                                state_->GetTransform(chain->GetTipId()));
  INTRINSIC_RT_ASSIGN_OR_RETURN(eigenmath::Matrix6Nd base_t_tip_jacobian,
                                state_->ComputeJacobian(chain->GetTipId()));
  // TODO(b/379261850): resolve anti-pattern that robot_tip_t_robot_tool is
  // needed before call to "Initialize()".
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      eigenmath::Matrix6Nd base_t_tool_jacobian,
      state_->ComputeJacobian(
          chain->GetTipId(),
          cartesian_impedance_trajectory_->GetInitialRobotTipTRobotTool()
              .translation()));

  CartStatePVA base_t_tip_last_commanded;
  base_t_tip_last_commanded.pose = init_base_t_tip;
  base_t_tip_last_commanded.velocity =
      base_t_tip_jacobian * previously_commanded_joint_state.velocity;
  base_t_tip_last_commanded.acceleration =
      base_t_tip_jacobian * previously_commanded_joint_state.acceleration;

  CartStatePVA base_t_tool_last_commanded;
  base_t_tool_last_commanded.pose =
      init_base_t_tip *
      cartesian_impedance_trajectory_->GetInitialRobotTipTRobotTool();
  base_t_tool_last_commanded.velocity =
      base_t_tool_jacobian * previously_commanded_joint_state.velocity;
  base_t_tool_last_commanded.acceleration =
      base_t_tool_jacobian * previously_commanded_joint_state.acceleration;
  INTRINSIC_RT_RETURN_IF_ERROR(
      cartesian_impedance_trajectory_->Initialize(base_t_tip_last_commanded));
  INTRINSIC_RT_RETURN_IF_ERROR(
      nullspace_trajectory_->Initialize(previously_commanded_joint_state));

  // Extract and set task constraints.
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      auto rt_constraints,
      cartesian_impedance::ToRealTimeConstraints(
          constraints_, joint_limits->GetSystemLimits(),
          cart_limits->GetDefaultCartesianLimits(), njoints_));

  INTRINSIC_RT_RETURN_IF_ERROR(controller_->SetConstraints(rt_constraints));

  INTRINSIC_RT_RETURN_IF_ERROR(is_settled_criterion_->Initialize());

  return controller_->ResetInternalState(
      base_t_tool_last_commanded.pose,
      Twist(base_t_tool_last_commanded.velocity),
      Acceleration(base_t_tool_last_commanded.acceleration),
      previously_commanded_joint_state);
}

// Sense logic for substepping at higher control frequency.
RealtimeStatus TrajectoryAdmittanceAction::SenseSubStep(
    const JointPositionSensor& jpos_sensor,
    const JointVelocityEstimator& jvel_estimator,
    const JointLimitsInterface& joint_limits,
    const CartesianLimitsInterface& cart_limits,
    const ManipulatorKinematics& kinematics, const ForceTorqueSensor& ft_sensor,
    const JointStatePVA& previous_joint_command, double speed_override) {
  INTRINSIC_RT_ASSIGN_OR_RETURN(const kinematics::Chain* chain,
                                kinematics.GetKinematicsChain(tip_id_));

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      cartesian_impedance::RealTimeCartesianTarget cartesian_target,
      cartesian_impedance_trajectory_->Step(speed_override));
  controller_->SetCartesianTarget(cartesian_target);

  // Propagate the nullspace target motion generator using the currently set
  // nullspace target, if we have a redundant robot. Otherwise, skip and save
  // computation time.
  if (njoints_ > 6) {
    INTRINSIC_RT_ASSIGN_OR_RETURN(
        cartesian_impedance::RealTimeNullspaceTarget nullspace_target,
        nullspace_trajectory_->Step(speed_override));
    controller_->SetNullspaceTarget(nullspace_target);
  }

  const Wrench post_sensor_dynamic_load_at_tip =
      ft_sensor.PostSensorDynamicLoadAtTip();
  if (post_sensor_dynamic_load_at_tip.cwiseAbs().maxCoeff() >
          kTooLargeMeasurement ||
      post_sensor_dynamic_load_at_tip.hasNaN()) {
    return InternalError(FixedStrCat<RealtimeStatus::kMaxMessageLength>(
        "post_sensor_dynamic_load_in_tip_frame out of bound, got ",
        eigenmath::ToFixedString(post_sensor_dynamic_load_at_tip.transpose())));
  }
  INTRINSIC_RT_RETURN_IF_ERROR(controller_->PrepareControl(
      chain->GetTipId(), ft_sensor.WrenchAtTip(),
      post_sensor_dynamic_load_at_tip, state_.value()));

  // Evaluate state variables.
  // Evaluate the trajectory phase, the smaller of both phase values will be
  // used. To be robust against trajectory generators that switch the phase
  // variable back to zero in periodic execution, std::max() enforces that the
  // state variable phase value can only increase.
  min_trajectory_phase_ =
      std::max(min_trajectory_phase_,
               std::min(cartesian_impedance_trajectory_->GetPhase(),
                        nullspace_trajectory_->GetPhase()));
  const bool is_done = min_trajectory_phase_ > 1.0 - kDoubleEqThreshold;

  // Update settling time computation.
  const double settled_for_seconds = controller_->UpdateSettlingTime(
      jvel_estimator.GetVelocityEstimate(),
      state_variable_config_.translational_velocity_error_threshold,
      state_variable_config_.angular_velocity_error_threshold,
      state_variable_config_.joint_velocity_threshold);

  INTRINSIC_RT_ASSIGN_OR_RETURN(auto jacobian, controller_->GetJacobian());

  const double elapsed_time_seconds =
      state_variables_.GetElapsedTimeSeconds() +
      1. / (icon_frequency_hz_ * num_controller_substeps_per_icon_cycle_);
  ;

  if (!task_t_tool_start_.has_value()) {
    task_t_tool_start_ = controller_->GetRobotTaskToTool();
  }

  const double translational_distance_traveled =
      cartesian_impedance::ComputeTranslationalDistanceTraveled(
          *task_t_tool_start_, controller_->GetRobotTaskToTool(),
          state_variable_config_.translational_distance_along);

  distance_tracker_->Add(controller_->GetRobotTaskToTool().translation());

  cartesian_impedance::CartesianErrorState cntrl_error_state =
      controller_->GetCartesianErrorState();

  bool force_reached = cntrl_error_state.wrench.head<3>().norm() <
                       state_variable_config_.force_settled_band;

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const bool is_settled,
      is_settled_criterion_->Update(
          jvel_estimator.GetVelocityEstimate().velocity,
          previous_joint_command.velocity, force_reached));

  state_variables_.Update({
      .current_task_t_tool = controller_->GetRobotTaskToTool(),
      .reference_task_t_tool =
          Pose3d(cartesian_target.task_t_tool_reference_orientation,
                 cartesian_target.task_t_tool_reference_position),
      .sensed_wrench = controller_->GetSensedWrenchAtToolInTaskFrame(),
      .manipulability = kinematics::ComputeManipulability(jacobian),
      .elapsed_time_seconds = elapsed_time_seconds,
      .translational_distance_traveled_m = translational_distance_traveled,
      .maximum_translational_displacement_in_window_m =
          distance_tracker_->GetMaximumDistance(),
      .is_done = is_done,
      .is_settled = is_settled,
      .settled_for_seconds = settled_for_seconds,
  });

  return OkStatus();
}

RealtimeStatus TrajectoryAdmittanceAction::Sense(SenseParameters params) {
  if (!state_.has_value()) {
    return FailedPreconditionError("Kinematics state not initialized.");
  }

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      (auto [jpos, jpos_sensor, jvel_estimator, joint_limits, cart_limits,
             kinematics]),
      (params.slot_map.GetInterfacesForSlot<
          JointPosition, JointPositionSensor, JointVelocityEstimator,
          JointLimitsInterface, CartesianLimitsInterface,
          ManipulatorKinematics>(arm_slot_id_)));
  const ForceTorqueSensor* ft_sensor =
      params.slot_map.GetInterfaceForSlot<ForceTorqueSensor>(ft_slot_id_);
  if (ft_sensor == nullptr) {
    return FailedPreconditionError(
        "Slot does not have ForceTorqueSensor feature interface");
  }

  JointStatePVA previous_joint_command;
  INTRINSIC_RT_RETURN_IF_ERROR(previous_joint_command.SetSize(njoints_));
  previous_joint_command.position =
      jpos->PreviousPositionSetpoints().position();
  previous_joint_command.velocity =
      jpos->PreviousPositionSetpoints().velocity_feedforward().value_or(
          jvel_estimator->GetVelocityEstimate().velocity);
  previous_joint_command.acceleration =
      jpos->PreviousPositionSetpoints().acceleration_feedforward().value_or(
          eigenmath::VectorNd::Zero(njoints_));

  // Run one Sense() substep - remaining substeps to be called in Control().
  INTRINSIC_RT_RETURN_IF_ERROR(SenseSubStep(
      *jpos_sensor, *jvel_estimator, *joint_limits, *cart_limits, *kinematics,
      *ft_sensor, previous_joint_command, params.speed_override));

  // Write reference pose and twist.
  const std::optional<cartesian_impedance::RealTimeCartesianTarget>&
      maybe_cartesian_target = controller_->GetCartesianTarget();
  if (maybe_cartesian_target == std::nullopt) {
    return FailedPreconditionError("Cartesian target not initialized.");
  }

  const Pose3d task_t_base =
      maybe_cartesian_target->robot_base_t_task.inverse();

  cartesian_impedance::CartesianErrorState cntrl_error_state_in_task_frame =
      cartesian_impedance::RotateCartesianErrorState(
          task_t_base.quaternion(), controller_->GetCartesianErrorState());

  // Write data into streaming output struct.
  cartesian_impedance::AdmittanceActionStreamingOutputStatus streaming_output;

  Eigen::Map<eigenmath::Vector3d>(streaming_output.error_state_position) =
      cntrl_error_state_in_task_frame.pose.head<3>();
  Eigen::Map<eigenmath::Vector3d>(streaming_output.error_state_orientation) =
      cntrl_error_state_in_task_frame.pose.tail<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.error_state_translational_velocity) =
      cntrl_error_state_in_task_frame.twist.head<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.error_state_angular_velocity) =
      cntrl_error_state_in_task_frame.twist.tail<3>();
  Eigen::Map<eigenmath::Vector3d>(streaming_output.error_state_force) =
      cntrl_error_state_in_task_frame.wrench.head<3>();
  Eigen::Map<eigenmath::Vector3d>(streaming_output.error_state_torque) =
      cntrl_error_state_in_task_frame.wrench.tail<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.previous_cartesian_translational_acceleration_command) =
      controller_->GetCartesianAccelerationCommand().head<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.previous_cartesian_angular_acceleration_command) =
      controller_->GetCartesianAccelerationCommand().tail<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.sensed_force_at_tool_in_task_frame) =
      controller_->GetSensedWrenchAtToolInTaskFrame().head<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.sensed_torque_at_tool_in_task_frame) =
      controller_->GetSensedWrenchAtToolInTaskFrame().tail<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.post_sensor_dynamics_force_in_task_frame) =
      controller_->GetPostSensorDynamicLoadInTaskFrame().head<3>();
  Eigen::Map<eigenmath::Vector3d>(
      streaming_output.post_sensor_dynamics_torque_in_task_frame) =
      controller_->GetPostSensorDynamicLoadInTaskFrame().tail<3>();
  streaming_output.settled_for_seconds =
      *state_variables_.GetSettledForSeconds();
  streaming_output.sensed_force_magnitude = *state_variables_.GetSensedForce();
  streaming_output.sensed_torque_magnitude =
      *state_variables_.GetSensedTorque();
  streaming_output.translational_distance_traveled =
      *state_variables_.GetTranslationalDistanceTraveled();
  streaming_output.maximum_translational_displacement_in_time_window =
      *state_variables_.GetMaximumTranslationalDisplacementInWindow();
  streaming_output.is_settled = state_variables_.GetIsSettled();

  Eigen::Map<eigenmath::Vector7d>(streaming_output.robot_tip_t_robot_tool);
  cartesian_impedance::CopyPoseToDoubles(
      maybe_cartesian_target->robot_tip_t_robot_tool,
      streaming_output.robot_tip_t_robot_tool);
  Eigen::Map<eigenmath::Vector7d>(streaming_output.robot_base_t_task);
  cartesian_impedance::CopyPoseToDoubles(
      maybe_cartesian_target->robot_base_t_task,
      streaming_output.robot_base_t_task);
  Eigen::Map<eigenmath::Vector7d>(streaming_output.task_t_tool_reference_pose) =
      eigenmath::Vector7d(
          maybe_cartesian_target->task_t_tool_reference_position.x(),
          maybe_cartesian_target->task_t_tool_reference_position.y(),
          maybe_cartesian_target->task_t_tool_reference_position.z(),
          maybe_cartesian_target->task_t_tool_reference_orientation.w(),
          maybe_cartesian_target->task_t_tool_reference_orientation.x(),
          maybe_cartesian_target->task_t_tool_reference_orientation.y(),
          maybe_cartesian_target->task_t_tool_reference_orientation.z());

  Eigen::Map<eigenmath::Vector6d>(streaming_output.tool_reference_twist) =
      maybe_cartesian_target->tool_reference_twist;
  Eigen::Map<eigenmath::Vector6d>(streaming_output.tool_reference_wrench) =
      maybe_cartesian_target->tool_reference_wrench;

  // Write streaming output.
  return params.streaming_io_access.WriteOutput(streaming_output);
}

RealtimeStatusOr<JointStatePVA> TrajectoryAdmittanceAction::ControlSubStep(
    const kinematics::InverseKinematicsInterface& ik,
    const ForceTorqueSensor& ft_sensor) {
  return controller_->ComputeControl(&ik, ft_sensor.WrenchAtTip());
}

RealtimeStatus TrajectoryAdmittanceAction::Control(ControlParameters params) {
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      (auto [jpos_sensor, jvel_estimator, joint_limits, cart_limits,
             kinematics]),
      (params.slot_map.GetInterfacesForSlot<
          JointPositionSensor, JointVelocityEstimator, JointLimitsInterface,
          CartesianLimitsInterface, ManipulatorKinematics>(arm_slot_id_)));
  const ForceTorqueSensor* ft_sensor =
      params.slot_map.GetInterfaceForSlot<ForceTorqueSensor>(ft_slot_id_);
  if (ft_sensor == nullptr) {
    return FailedPreconditionError(
        "Slot does not have ForceTorqueSensor feature interface");
  }

  const auto& ik = kinematics->GetInverseKinematicsSolver();
  INTRINSIC_RT_ASSIGN_OR_RETURN(JointStatePVA joint_command,
                                ControlSubStep(ik, *ft_sensor));

  // Run additional substeps. We run "num_controller_substeps - 1" cycles here
  // because the first substep was in Sense().
  for (int substep = 0; substep < num_controller_substeps_per_icon_cycle_ - 1;
       substep++) {
    INTRINSIC_RT_RETURN_IF_ERROR(SenseSubStep(
        *jpos_sensor, *jvel_estimator, *joint_limits, *cart_limits, *kinematics,
        *ft_sensor, joint_command, params.speed_override));

    INTRINSIC_RT_ASSIGN_OR_RETURN(joint_command,
                                  ControlSubStep(ik, *ft_sensor));
  }

  INTRINSIC_RT_ASSIGN_OR_RETURN(
      (auto [jpos]),
      (params.slot_map.GetMutableInterfacesForSlot<JointPosition>(
          arm_slot_id_)));

  // Write new joint position setpoint to feature interface.
  INTRINSIC_RT_ASSIGN_OR_RETURN(
      const auto setpoints, JointPositionCommand::Create(
                                joint_command.position, joint_command.velocity,
                                joint_command.acceleration));
  INTRINSIC_RT_RETURN_IF_ERROR(jpos->SetPositionSetpoints(setpoints));

  // Write sensed wrench to WrenchAtEndeffector feature interface.
  ProcessWrenchAtEndeffector* process_wrench_at_tip =
      params.slot_map.GetMutableInterfaceForSlot<ProcessWrenchAtEndeffector>(
          arm_slot_id_);
  if (process_wrench_at_tip != nullptr && ft_sensor != nullptr) {
    // Set the process wrench at the tip, such that it can be taken into account
    // by the ROEM's own dynamics.
    process_wrench_at_tip->SetProcessWrenchAtTip(ft_sensor->WrenchAtTip());
  }

  return OkStatus();
}

RealtimeStatusOr<StateVariableValue>
TrajectoryAdmittanceAction::GetStateVariable(absl::string_view name) const {
  return state_variables_.GetStateVariable(name);
}

intrinsic_proto::icon::v1::ActionSignature
TrajectoryAdmittanceAction::GetSignature() {
  ActionSignatureBuilder builder(TrajectoryAdmittanceInfo::kActionTypeName,
                                 TrajectoryAdmittanceInfo::kActionDescription);
  CHECK_OK(
      builder.SetFixedParametersType<TrajectoryAdmittanceInfo::FixedParams>());
  CHECK_OK(
      builder.AddPartSlot(TrajectoryAdmittanceInfo::kArmSlotName,
                          TrajectoryAdmittanceInfo::kArmSlotDescription,
                          /*required_feature_interfaces=*/
                          {
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_JOINT_POSITION,
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_JOINT_POSITION_SENSOR,
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_JOINT_VELOCITY_ESTIMATOR,
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_CARTESIAN_LIMITS,
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_JOINT_LIMITS,
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_MANIPULATOR_KINEMATICS,
                          }));
  CHECK_OK(
      builder.AddPartSlot(TrajectoryAdmittanceInfo::kForceTorqueSlotName,
                          TrajectoryAdmittanceInfo::kForceTorqueSlotDescription,
                          /*required_feature_interfaces=*/
                          {
                              intrinsic_proto::icon::v1::FeatureInterfaceTypes::
                                  FEATURE_INTERFACE_FORCE_TORQUE_SENSOR,
                          }));
  CHECK_OK(AdmittanceStateVariables::RegisterVariables(builder));
  CHECK_OK(
      builder.AddStreamingOutput<TrajectoryAdmittanceInfo::StreamingOutput>(
          TrajectoryAdmittanceInfo::kStreamingOutputName,
          TrajectoryAdmittanceInfo::kStreamingOutputDescription));
  return builder.Finish();
}

}  // namespace intrinsic::icon
