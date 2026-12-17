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

#include "intrinsic/icon/hardware_modules/franka/fci.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>

#include "absl/functional/bind_front.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/robot_state.h"
#include "google/protobuf/repeated_field.h"
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_interface_traits.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/hardware_module_registry.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command_utils.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state_utils.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/hardware_modules/franka/fci.pb.h"
#include "intrinsic/icon/hardware_modules/franka/fci_robot_wrapper.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/duration.h"
#include "intrinsic/icon/utils/fixed_str_cat.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_guard.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace fci {

using ::intrinsic::icon::FixedStrCat;
using ::intrinsic::icon::OkStatus;
using ::intrinsic::icon::RealtimeStatus;
using ::intrinsic_fbs::JointAccelerationState;
using ::intrinsic_fbs::JointPositionState;
using ::intrinsic_fbs::JointTorqueCommand;
using ::intrinsic_fbs::JointTorqueState;
using ::intrinsic_fbs::JointVelocityState;

namespace {

constexpr int kNumCartesianDofs = 6;
constexpr Duration kStaleRobotStateDuration = Seconds(1);
constexpr Duration kStaleCommandDuration = Milliseconds(5);
constexpr Duration kStaleCommandFaultDuration = Milliseconds(50);

const char* ControlStateToString(FciHwModule::ControlState cs)
    INTRINSIC_CHECK_REALTIME_SAFE {
  switch (cs) {
    case FciHwModule::ControlState::kUninit:
      return "uninit";
    case FciHwModule::ControlState::kZeroTorque:
      return "zero_torque";
    case FciHwModule::ControlState::kTorque:
      return "torque";
  }
  return "<Bad ControlState>";
}

template <typename T>
absl::Status VerifyRepeatedSize(
    const ::google::protobuf::RepeatedField<T>& repeated, int expected_size,
    absl::string_view field) {
  if (repeated.size() != expected_size) {
    return absl::InvalidArgumentError(
        absl::StrCat("Wrong number of values for ", field, ". Expected ",
                     expected_size, ", got ", repeated.size()));
  }
  return absl::OkStatus();
}

absl::Status VerifyFiniteAndAtLeast(
    const ::google::protobuf::RepeatedField<double>& repeated, double min_value,
    absl::string_view field) {
  for (int i = 0; i < repeated.size(); ++i) {
    const double value = repeated.at(i);
    if (!std::isfinite(value) || value < min_value) {
      return absl::InvalidArgumentError(
          absl::StrCat("Invalid value ", value, " at index ", i, " for ", field,
                       ". Expected finite value >= ", min_value));
    }
  }
  return absl::OkStatus();
}

absl::Status VerifyThresholdPair(
    const ::google::protobuf::RepeatedField<double>& lower,
    const ::google::protobuf::RepeatedField<double>& upper, int expected_size,
    absl::string_view lower_field, absl::string_view upper_field) {
  INTR_RETURN_IF_ERROR(VerifyRepeatedSize(lower, expected_size, lower_field));
  INTR_RETURN_IF_ERROR(VerifyRepeatedSize(upper, expected_size, upper_field));
  INTR_RETURN_IF_ERROR(VerifyFiniteAndAtLeast(lower, 0.0, lower_field));
  INTR_RETURN_IF_ERROR(VerifyFiniteAndAtLeast(upper, 0.0, upper_field));
  for (int i = 0; i < expected_size; ++i) {
    if (lower.at(i) > upper.at(i)) {
      return absl::InvalidArgumentError(absl::StrCat(
          lower_field, "[", i, "] (", lower.at(i), ") must be <= ", upper_field,
          "[", i, "] (", upper.at(i), ")"));
    }
  }
  return absl::OkStatus();
}

template <size_t N>
std::array<double, N> RepeatedToArray(
    const ::google::protobuf::RepeatedField<double>& repeated) {
  std::array<double, N> out_array{};
  for (size_t i = 0; i < N; ++i) {
    out_array[i] = repeated.at(static_cast<int>(i));
  }
  return out_array;
}

absl::Status VerifyCollisionBehavior(
    const ::intrinsic_proto::icon::FciConfig& config) {
  if (!config.has_collision_behavior()) {
    return absl::OkStatus();
  }
  const auto& cb = config.collision_behavior();
  INTR_RETURN_IF_ERROR(VerifyThresholdPair(
      cb.lower_torque_thresholds_acceleration(),
      cb.upper_torque_thresholds_acceleration(), FciHwModule::kNumJoints,
      "collision_behavior.lower_torque_thresholds_acceleration",
      "collision_behavior.upper_torque_thresholds_acceleration"));
  INTR_RETURN_IF_ERROR(VerifyThresholdPair(
      cb.lower_torque_thresholds_nominal(),
      cb.upper_torque_thresholds_nominal(), FciHwModule::kNumJoints,
      "collision_behavior.lower_torque_thresholds_nominal",
      "collision_behavior.upper_torque_thresholds_nominal"));
  INTR_RETURN_IF_ERROR(VerifyThresholdPair(
      cb.lower_force_thresholds_acceleration(),
      cb.upper_force_thresholds_acceleration(), kNumCartesianDofs,
      "collision_behavior.lower_force_thresholds_acceleration",
      "collision_behavior.upper_force_thresholds_acceleration"));
  INTR_RETURN_IF_ERROR(VerifyThresholdPair(
      cb.lower_force_thresholds_nominal(), cb.upper_force_thresholds_nominal(),
      kNumCartesianDofs, "collision_behavior.lower_force_thresholds_nominal",
      "collision_behavior.upper_force_thresholds_nominal"));
  return absl::OkStatus();
}

absl::StatusOr<std::optional<CollisionBehavior>> ParseCollisionBehavior(
    const ::intrinsic_proto::icon::FciConfig& config) {
  INTR_RETURN_IF_ERROR(VerifyCollisionBehavior(config));
  if (!config.has_collision_behavior()) {
    return std::nullopt;
  }
  const auto& cb = config.collision_behavior();
  CollisionBehavior collision_behavior;
  collision_behavior.lower_torque_thresholds_acceleration =
      RepeatedToArray<FciHwModule::kNumJoints>(
          cb.lower_torque_thresholds_acceleration());
  collision_behavior.upper_torque_thresholds_acceleration =
      RepeatedToArray<FciHwModule::kNumJoints>(
          cb.upper_torque_thresholds_acceleration());
  collision_behavior.lower_torque_thresholds_nominal =
      RepeatedToArray<FciHwModule::kNumJoints>(
          cb.lower_torque_thresholds_nominal());
  collision_behavior.upper_torque_thresholds_nominal =
      RepeatedToArray<FciHwModule::kNumJoints>(
          cb.upper_torque_thresholds_nominal());
  collision_behavior.lower_force_thresholds_acceleration =
      RepeatedToArray<kNumCartesianDofs>(
          cb.lower_force_thresholds_acceleration());
  collision_behavior.upper_force_thresholds_acceleration =
      RepeatedToArray<kNumCartesianDofs>(
          cb.upper_force_thresholds_acceleration());
  collision_behavior.lower_force_thresholds_nominal =
      RepeatedToArray<kNumCartesianDofs>(cb.lower_force_thresholds_nominal());
  collision_behavior.upper_force_thresholds_nominal =
      RepeatedToArray<kNumCartesianDofs>(cb.upper_force_thresholds_nominal());
  return collision_behavior;
}

bool AreAllFinite(const std::array<double, FciHwModule::kNumJoints>& values)
    INTRINSIC_CHECK_REALTIME_SAFE {
  for (double value : values) {
    if (!std::isfinite(value)) {
      return false;
    }
  }
  return true;
}

}  // namespace

FciHwModule::~FciHwModule() {
  if (absl::Status status = Shutdown(); !status.ok()) {
    LOG(WARNING) << "Failed to shut down " << kHwModuleTypeName
                 << " in destructor: " << status;
  }
}

void FciHwModule::UpdateLatestStatus(const icon::RealtimeStatus& status) {
  if (status != last_read_status_) {
    *latest_status_buffer_.GetFreeBuffer() = status;
    if (!latest_status_buffer_.CommitFreeBuffer()) {
      INTRINSIC_RT_LOG_THROTTLED(WARNING)
          << "Failed to commit latest status buffer.";
    }
    last_read_status_ = status;
  }
}

absl::Status FciHwModule::Init(
    intrinsic::icon::HardwareModuleInitContext& init_context) {
  INTRINSIC_ASSERT_NON_REALTIME();
  intrinsic::icon::HardwareInterfaceRegistry& interface_registry =
      init_context.GetInterfaceRegistry();
  const intrinsic::icon::ModuleConfig& module_config =
      init_context.GetModuleConfig();

  if (module_config.GetRealtimeClock() != nullptr) {
    return absl::InvalidArgumentError(
        "The FciHwModule cannot drive the clock.");
  }
  init_context.DisableMallocGuard();

  // Get the initial configuration.
  INTR_ASSIGN_OR_RETURN(
      config_, module_config.GetConfig<::intrinsic_proto::icon::FciConfig>());
  LOG(INFO) << "Starting " << kHwModuleTypeName << " with config:\n" << config_;

  if (config_.ip_addr().empty()) {
    return absl::InvalidArgumentError("FciConfig.ip_addr must not be empty.");
  }
  INTR_ASSIGN_OR_RETURN(collision_behavior_, ParseCollisionBehavior(config_));

  init_context.EnableCycleTimeMetrics(absl::Milliseconds(1),
                                      /*log_cycle_time_warnings=*/true);

  // Initialize the shared memory.
  INTR_ASSIGN_OR_RETURN(
      joint_position_state_,
      interface_registry.AdvertiseMutableInterface<JointPositionState>(
          "joint_position_state", kNumJoints));
  INTR_ASSIGN_OR_RETURN(
      joint_velocity_state_,
      interface_registry.AdvertiseMutableInterface<JointVelocityState>(
          "joint_velocity_state", kNumJoints));
  INTR_ASSIGN_OR_RETURN(
      joint_acceleration_state_,
      interface_registry.AdvertiseMutableInterface<JointAccelerationState>(
          "joint_acceleration_state", kNumJoints));
  INTR_ASSIGN_OR_RETURN(
      joint_torque_state_,
      interface_registry.AdvertiseMutableInterface<JointTorqueState>(
          "joint_torque_state", kNumJoints));
  INTR_ASSIGN_OR_RETURN(
      joint_torque_command_,
      interface_registry.AdvertiseInterface<JointTorqueCommand>(
          "joint_torque_command", kNumJoints));

  // Use RealtimeConfig::kIgnore because upstream libfranka's
  // hasRealtimeKernel() only checks /sys/kernel/realtime, which is absent on
  // mainline Linux 6.12+ PREEMPT_RT and Intrinsic OS kernels. libfranka still
  // attempts to raise scheduler priority with kIgnore, and RobotWrapper applies
  // ICON's realtime ThreadOptions to the dedicated control thread.
  constexpr ::franka::RealtimeConfig kRealtimeConfig =
      ::franka::RealtimeConfig::kIgnore;
  if (robot_factory_) {
    INTR_ASSIGN_OR_RETURN(fci_robot_,
                          robot_factory_(config_.ip_addr(), kRealtimeConfig));
    if (fci_robot_ == nullptr) {
      return absl::InternalError("Robot factory returned a null robot.");
    }
  } else {
    INTR_ASSIGN_OR_RETURN(fci_robot_,
                          ::intrinsic::franka::RobotWrapper::Create(
                              config_.ip_addr(), kRealtimeConfig,
                              module_config.GetIconThreadOptions()));
  }

  return absl::OkStatus();
}

RealtimeStatus FciHwModule::Activate() {
  if (is_activated_.load(std::memory_order_acquire)) {
    return OkStatus();
  }
  if (fci_robot_ == nullptr) {
    return icon::FailedPreconditionError("Robot interface is not initialized.");
  }

  if (config_.enable_automatic_error_recovery_at_start()) {
    absl::Status automatic_error_recovery_status =
        fci_robot_->automaticErrorRecovery();
    if (!automatic_error_recovery_status.ok()) {
      return icon::FailedPreconditionError(
          FixedStrCat<RealtimeStatus::kMaxMessageLength>(
              "Failed to activate automatic error recovery: ",
              automatic_error_recovery_status.message()));
    }
    INTRINSIC_RT_LOG(INFO) << "Automatic error recovery is activated.";
  }

  if (collision_behavior_.has_value()) {
    INTRINSIC_RT_LOG(INFO) << "Collision behavior is set.";
    absl::Status set_collision_behavior_status =
        fci_robot_->setCollisionBehavior(
            collision_behavior_->lower_torque_thresholds_acceleration,
            collision_behavior_->upper_torque_thresholds_acceleration,
            collision_behavior_->lower_torque_thresholds_nominal,
            collision_behavior_->upper_torque_thresholds_nominal,
            collision_behavior_->lower_force_thresholds_acceleration,
            collision_behavior_->upper_force_thresholds_acceleration,
            collision_behavior_->lower_force_thresholds_nominal,
            collision_behavior_->upper_force_thresholds_nominal);

    if (!set_collision_behavior_status.ok()) {
      INTRINSIC_RT_LOG(ERROR) << "Failed to set Collision Behavior: "
                              << set_collision_behavior_status.message();
    }
  }

  // Reset control state so we start cleanly and send zero torque until a fresh
  // command arrives.
  prev_state_ = ControlState::kUninit;
  UpdateLatestStatus(icon::OkStatus());

  // Push one update for the robot state. This ensures the first call to
  // ReadStatus returns a value.
  auto robot_state_or = fci_robot_->readOnce();
  if (!robot_state_or.ok()) {
    return icon::FailedPreconditionError(
        FixedStrCat<RealtimeStatus::kMaxMessageLength>(
            "Failed to read the robot during initialization. Error: ",
            robot_state_or.status().message()));
  }
  const ::franka::RobotState& initial_robot_state = *robot_state_or;

  auto* robot_state_buffer = robot_state_buffer_.GetFreeBuffer();
  robot_state_buffer->emplace();
  *robot_state_buffer = {.error = icon::OkStatus(),
                         .robot_state = initial_robot_state,
                         .time = Clock::Now()};
  if (!robot_state_buffer_.CommitFreeBuffer()) {
    INTRINSIC_RT_LOG(WARNING) << "Failed to commit initial robot state buffer.";
  }

  INTRINSIC_RT_LOG(INFO) << "Position read on activate: "
                         << initial_robot_state.q.at(0) << ", "
                         << initial_robot_state.q.at(1) << ", "
                         << initial_robot_state.q.at(2) << ", "
                         << initial_robot_state.q.at(3) << ", "
                         << initial_robot_state.q.at(4) << ", "
                         << initial_robot_state.q.at(5) << ", "
                         << initial_robot_state.q.at(6);

  // Write a nullopt into the command buffer. This ensures any previous command
  // is ignored (though typically it will be stale).
  std::optional<Command>* command = command_buffer_.GetFreeBuffer();
  *command = std::nullopt;
  if (!command_buffer_.CommitFreeBuffer()) {
    INTRINSIC_RT_LOG(WARNING) << "Failed to reset command buffer on activate.";
  }

  absl::Status status = fci_robot_->StartControl(
      absl::bind_front(&FciHwModule::CyclicTorqueCallback, this),
      [this](icon::RealtimeStatus error) {
        auto* robot_state_buffer = robot_state_buffer_.GetFreeBuffer();
        robot_state_buffer->emplace();
        (*robot_state_buffer) = {.error = error,
                                 .robot_state = ::franka::RobotState(),
                                 .time = Clock::Now()};
        if (!robot_state_buffer_.CommitFreeBuffer()) {
          INTRINSIC_RT_LOG_THROTTLED(WARNING)
              << "Failed to commit error state to robot state buffer.";
        }
        INTRINSIC_RT_LOG_THROTTLED(ERROR)
            << "Error callback: " << error.message();
      });
  if (!status.ok()) {
    return icon::FailedPreconditionError(status.message());
  }

  is_activated_.store(true, std::memory_order_release);

  return OkStatus();
}

RealtimeStatus FciHwModule::Deactivate() {
  if (!is_activated_.exchange(false, std::memory_order_acq_rel)) {
    return OkStatus();
  }
  if (fci_robot_ == nullptr) {
    return OkStatus();
  }

  INTRINSIC_RT_LOG(INFO) << "Stopping robot.";
  // Intentionally swallow Stop() errors (e.g., if the control thread exited
  // with an exception, which is already surfaced via error_callback/ReadStatus)
  // because Deactivate() failures are treated as fatal faults by ICON and would
  // block re-activation.
  if (absl::Status status = fci_robot_->Stop(); !status.ok()) {
    INTRINSIC_RT_LOG(WARNING)
        << "Failed to deactivate hwm! Error: " << status.message();
  } else {
    INTRINSIC_RT_LOG(INFO) << "Successfully stopped robot.";
  }
  return OkStatus();
}

absl::Status FciHwModule::EnableMotion() { return absl::OkStatus(); }

absl::Status FciHwModule::DisableMotion() { return absl::OkStatus(); }

RealtimeStatus FciHwModule::Disabled() {
  // Immediately clear the command buffer so the control thread switches to
  // zero-torque mode on the next tick instead of waiting for the stale timeout.
  std::optional<Command>* command = command_buffer_.GetFreeBuffer();
  *command = std::nullopt;
  if (!command_buffer_.CommitFreeBuffer()) {
    INTRINSIC_RT_LOG_THROTTLED(WARNING)
        << "Failed to clear command buffer on Disabled().";
  }
  return OkStatus();
}

absl::Status FciHwModule::ClearFaults() {
  INTRINSIC_ASSERT_NON_REALTIME();
  icon::RealtimeStatus* latest_status = nullptr;
  latest_status_buffer_.GetActiveBuffer(&latest_status);
  if (latest_status->ok()) {
    return absl::OkStatus();
  }
  // AbortedError indicates to ICON that this HWM cannot recover itself but
  // needs a process restart.
  return absl::AbortedError(latest_status->message());
}

absl::Status FciHwModule::Shutdown() {
  INTRINSIC_ASSERT_NON_REALTIME();
  if (RealtimeStatus status = Deactivate(); !status.ok()) {
    LOG(WARNING) << "Failed to deactivate cleanly in shutdown! "
                 << status.ToString();
  }
  return absl::OkStatus();
}

RealtimeStatus FciHwModule::ReadStatus() {
  std::optional<RobotStateWrapper>* robot_state_wrapper = nullptr;
  bool has_new_update =
      robot_state_buffer_.GetActiveBuffer(&robot_state_wrapper);
  if (!robot_state_wrapper->has_value()) {
    UpdateLatestStatus(icon::OkStatus());
    return icon::OkStatus();  // Expected during initialization.
  }
  if (const icon::RealtimeStatus& status = robot_state_wrapper->value().error;
      !status.ok()) {
    INTRINSIC_RT_LOG_THROTTLED(ERROR) << "ReadStatus: " << status.message();
    UpdateLatestStatus(status);
    return status;
  }
  if (!has_new_update) {
    Duration time_since_last_update =
        Clock::Now() - (*robot_state_wrapper)->time;
    if (time_since_last_update > kStaleRobotStateDuration) {
      icon::RealtimeStatus stale_status = icon::FailedPreconditionError(
          "Robot state update is stale over 1 second.");
      UpdateLatestStatus(stale_status);
      return stale_status;
    }
    UpdateLatestStatus(icon::OkStatus());
    return icon::OkStatus();
  }

  // Push data up to the interfaces.
  const ::franka::RobotState& state = (*robot_state_wrapper)->robot_state;
  for (int dof = 0; dof < kNumJoints; ++dof) {
    joint_position_state_->mutable_position()->Mutate(dof, state.q.at(dof));
    joint_velocity_state_->mutable_velocity()->Mutate(dof, state.dq.at(dof));
    joint_acceleration_state_->mutable_acceleration()->Mutate(dof, 0.0);
    joint_torque_state_->mutable_torque()->Mutate(dof, state.tau_J.at(dof));
  }
  const Time update_time = (*robot_state_wrapper)->time;
  joint_position_state_.UpdatedAt(update_time);
  joint_velocity_state_.UpdatedAt(update_time);
  joint_acceleration_state_.UpdatedAt(update_time);
  joint_torque_state_.UpdatedAt(update_time);

  UpdateLatestStatus(icon::OkStatus());
  return icon::OkStatus();
}

RealtimeStatus FciHwModule::ApplyCommand() {
  std::array<double, kNumJoints> torque_command{};
  std::copy(joint_torque_command_->torque()->begin(),
            joint_torque_command_->torque()->end(), torque_command.begin());
  const Time last_updated_time = joint_torque_command_.LastUpdatedTime();

  if (last_updated_time > Time() && !AreAllFinite(torque_command)) {
    // Clear any previously buffered valid torque immediately so the control
    // thread does not keep re-applying it while the fault is handled.
    std::optional<Command>* command = command_buffer_.GetFreeBuffer();
    *command = std::nullopt;
    if (!command_buffer_.CommitFreeBuffer()) {
      INTRINSIC_RT_LOG_THROTTLED(WARNING)
          << "Failed to clear command buffer on non-finite command.";
    }
    return icon::InvalidArgumentError(
        "Non-finite joint torque command received.");
  }

  std::optional<Command>* command = command_buffer_.GetFreeBuffer();
  command->emplace();
  (*command)->values = torque_command;
  (*command)->last_updated_time = last_updated_time;

  if (!command_buffer_.CommitFreeBuffer()) {
    INTRINSIC_RT_LOG_THROTTLED(WARNING)
        << "Failed to commit command buffer in ApplyCommand().";
  }

  return OkStatus();
}

::franka::Torques FciHwModule::CyclicTorqueCallback(
    const std::function<bool()>& is_exit_requested,
    const ::franka::RobotState& robot_state, ::franka::Duration duration) {
  const Time now = Clock::Now();

  // Read the latest update from the command buffer. When idle, disabled, or
  // briefly stale (<= kStaleCommandFaultDuration), send zero torque
  // (gravity-compensated by Franka FCI). If a previously active command stays
  // stale beyond kStaleCommandFaultDuration, fault and stop the control loop so
  // the arm cannot drift indefinitely under zero torque.
  std::optional<Command>* command = nullptr;
  command_buffer_.GetActiveBuffer(&command);

  ControlState new_state = ControlState::kZeroTorque;
  std::array<double, kNumJoints> final_command_torques{};
  icon::RealtimeStatus state_status = icon::OkStatus();
  bool stale_command_timed_out = false;
  if (command->has_value() && (*command)->last_updated_time > Time()) {
    const Duration command_age = now - (*command)->last_updated_time;
    if (command_age <= kStaleCommandDuration) {
      final_command_torques = (*command)->values;
      new_state = ControlState::kTorque;
    } else if (command_age > kStaleCommandFaultDuration) {
      stale_command_timed_out = true;
      state_status = icon::DeadlineExceededError(
          "Joint torque command from ICON has been stale for over 50ms.");
      INTRINSIC_RT_LOG(ERROR) << state_status.message();
    }
  }

  // Push the robot state (or stale-command timeout fault) to the realtime loop.
  auto* robot_state_buffer = robot_state_buffer_.GetFreeBuffer();
  robot_state_buffer->emplace();
  (*robot_state_buffer) = {
      .error = state_status, .robot_state = robot_state, .time = now};
  if (!robot_state_buffer_.CommitFreeBuffer()) {
    INTRINSIC_RT_LOG_THROTTLED(WARNING)
        << "Failed to commit robot state buffer in control callback.";
  }

  // Guard against ever sending non-finite torques to libfranka.
  if (!AreAllFinite(final_command_torques)) {
    INTRINSIC_RT_LOG_THROTTLED(ERROR)
        << "Computed non-finite torque command; sending zero torque.";
    final_command_torques = {};
  }

  // Log control state transitions (low throughput unless oscillating).
  if (new_state != prev_state_) {
    INTRINSIC_RT_LOG(INFO) << "Switched from control state '"
                           << ControlStateToString(prev_state_) << "' to '"
                           << ControlStateToString(new_state) << "'.";
  }
  prev_state_ = new_state;

  if (stale_command_timed_out) {
    // Stop the libfranka control loop immediately rather than continuing to
    // stream zero torque without damping.
    return MotionFinished(::franka::Torques(final_command_torques));
  }

  if (is_exit_requested()) {
    INTRINSIC_RT_LOG(INFO) << "Exit requested. Stopping the callback.";
    // This call ends the loop in libfranka.
    return MotionFinished(::franka::Torques(final_command_torques));
  }
  return ::franka::Torques(final_command_torques);
}

}  // namespace fci
}  // namespace intrinsic

// Register the interfaces we use.
namespace intrinsic::icon {
namespace hardware_interface_traits {
INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointPositionState,
                                 intrinsic_fbs::BuildJointPositionState,
                                 "intrinsic_fbs.JointPositionState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointVelocityState,
                                 intrinsic_fbs::BuildJointVelocityState,
                                 "intrinsic_fbs.JointVelocityState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointAccelerationState,
                                 intrinsic_fbs::BuildJointAccelerationState,
                                 "intrinsic_fbs.JointAccelerationState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointTorqueState,
                                 intrinsic_fbs::BuildJointTorqueState,
                                 "intrinsic_fbs.JointTorqueState")

INTRINSIC_ADD_HARDWARE_INTERFACE(intrinsic_fbs::JointTorqueCommand,
                                 intrinsic_fbs::BuildJointTorqueCommand,
                                 "intrinsic_fbs.JointTorqueCommand")

}  // namespace hardware_interface_traits
}  // namespace intrinsic::icon
REGISTER_HARDWARE_MODULE(::intrinsic::fci::FciHwModule);
