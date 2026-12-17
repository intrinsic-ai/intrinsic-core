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

#include "intrinsic/icon/hardware_modules/franka/fci_robot_wrapper.h"

#include <array>
#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "absl/functional/bind_front.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/exception.h"
#include "franka/robot.h"
#include "franka/robot_state.h"
#include "intrinsic/icon/utils/log.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/rt_thread.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/thread/thread_options.h"

namespace intrinsic {
namespace franka {

RobotWrapper::~RobotWrapper() {
  if (absl::Status status = Stop(); !status.ok()) {
    INTRINSIC_RT_LOG(WARNING)
        << "Failed to cleanly stop Franka control thread during destruction: "
        << status.message();
  }
}

absl::StatusOr<std::unique_ptr<RobotWrapper>> RobotWrapper::Create(
    const std::string& franka_address, ::franka::RealtimeConfig realtime_config,
    ThreadOptions control_thread_options) {
  try {
    return std::make_unique<RobotWrapper>(
        ::franka::Robot(franka_address, realtime_config),
        std::move(control_thread_options));
  } catch (const ::franka::CommandException& e) {
    return absl::InternalError(
        absl::StrCat("CommandException during robot creation: ", e.what()));
  } catch (const ::franka::NetworkException& e) {
    return absl::InternalError(
        absl::StrCat("NetworkException during robot creation: ", e.what()));
  } catch (const std::exception& e) {
    return absl::UnknownError(
        absl::StrCat("Unknown Exception during robot creation: ", e.what()));
  } catch (...) {
    return absl::UnknownError(
        "Unknown failure occurred during robot creation.");
  }
}

absl::Status RobotWrapper::automaticErrorRecovery() {
  try {
    fci_robot_.automaticErrorRecovery();
    return absl::OkStatus();
  } catch (const ::franka::CommandException& e) {
    return absl::InternalError(absl::StrCat("CommandException: ", e.what()));
  } catch (const ::franka::NetworkException& e) {
    return absl::InternalError(absl::StrCat("NetworkException: ", e.what()));
  } catch (const std::exception& e) {
    return absl::UnknownError(absl::StrCat("Unknown Exception: ", e.what()));
  } catch (...) {
    return absl::UnknownError("Unknown failure occurred.");
  }
}

absl::Status RobotWrapper::setCollisionBehavior(
    const std::array<double, 7>& lower_torque_thresholds_acceleration,
    const std::array<double, 7>& upper_torque_thresholds_acceleration,
    const std::array<double, 7>& lower_torque_thresholds_nominal,
    const std::array<double, 7>& upper_torque_thresholds_nominal,
    const std::array<double, 6>& lower_force_thresholds_acceleration,
    const std::array<double, 6>& upper_force_thresholds_acceleration,
    const std::array<double, 6>& lower_force_thresholds_nominal,
    const std::array<double, 6>& upper_force_thresholds_nominal) {
  try {
    fci_robot_.setCollisionBehavior(
        lower_torque_thresholds_acceleration,
        upper_torque_thresholds_acceleration, lower_torque_thresholds_nominal,
        upper_torque_thresholds_nominal, lower_force_thresholds_acceleration,
        upper_force_thresholds_acceleration, lower_force_thresholds_nominal,
        upper_force_thresholds_nominal);
    return absl::OkStatus();
  } catch (const ::franka::CommandException& e) {
    return absl::InternalError(absl::StrCat("CommandException: ", e.what()));
  } catch (const ::franka::NetworkException& e) {
    return absl::InternalError(absl::StrCat("NetworkException: ", e.what()));
  } catch (const std::exception& e) {
    return absl::UnknownError(absl::StrCat("Unknown Exception: ", e.what()));
  } catch (...) {
    return absl::UnknownError("Unknown failure occurred.");
  }
}

absl::StatusOr<::franka::RobotState> RobotWrapper::readOnce() {
  try {
    return fci_robot_.readOnce();
  } catch (const ::franka::NetworkException& e) {
    return absl::InternalError(absl::StrCat("NetworkException: ", e.what()));
  } catch (const ::franka::InvalidOperationException& e) {
    return absl::InternalError(
        absl::StrCat("InvalidOperationException: ", e.what()));
  } catch (const std::exception& e) {
    return absl::UnknownError(absl::StrCat("Unknown Exception: ", e.what()));
  } catch (...) {
    return absl::UnknownError("Unknown failure occurred.");
  }
}

absl::Status RobotWrapper::StartControl(
    std::function<::franka::Torques(const std::function<bool()>&,
                                    const ::franka::RobotState&,
                                    ::franka::Duration)>
        control_callback,
    std::function<void(icon::RealtimeStatus error)> error_callback,
    bool limit_rate, double cutoff_frequency) {
  if (!control_callback) {
    return absl::InvalidArgumentError("control_callback must not be empty.");
  }
  if (control_thread_.joinable()) {
    return absl::FailedPreconditionError(
        "Did not RobotWrapper::Stop previous control call.");
  }

  stop_requested_.store(false, std::memory_order_release);
  control_thread_had_error_.store(false, std::memory_order_release);

  // Bind the callback before starting the realtime control thread so neither
  // std::function construction nor per-tick argument conversion allocates on
  // the control thread.
  std::function<bool()> is_exit_requested = [this]() {
    return stop_requested_.load(std::memory_order_acquire);
  };
  std::function<::franka::Torques(const ::franka::RobotState&,
                                  ::franka::Duration)>
      bound_callback = absl::bind_front(std::move(control_callback),
                                        std::move(is_exit_requested));

  INTR_ASSIGN_OR_RETURN(
      control_thread_,
      CreateRealtimeCapableThread(
          control_thread_options_,
          [this, bound_callback = std::move(bound_callback),
           error_callback = std::move(error_callback), limit_rate,
           cutoff_frequency]() mutable -> int {
            try {
              fci_robot_.control(std::move(bound_callback), limit_rate,
                                 cutoff_frequency);
              return 0;
            } catch (const std::exception& e) {
              control_thread_had_error_.store(true, std::memory_order_release);
              if (error_callback) {
                error_callback(icon::FailedPreconditionError(e.what()));
              }
              INTRINSIC_RT_LOG(ERROR) << "Exception: " << e.what();
              return -1;
            } catch (...) {
              control_thread_had_error_.store(true, std::memory_order_release);
              if (error_callback) {
                error_callback(
                    icon::FailedPreconditionError("Unknown failure occurred."));
              }
              INTRINSIC_RT_LOG(ERROR) << "Unknown failure occurred.";
              return -1;
            }
          }));
  return absl::OkStatus();
}

absl::Status RobotWrapper::Stop() {
  stop_requested_.store(true, std::memory_order_release);
  if (control_thread_.joinable()) {
    control_thread_.join();
  }
  stop_requested_.store(false, std::memory_order_release);
  if (control_thread_had_error_.exchange(false, std::memory_order_acq_rel)) {
    return absl::InternalError(
        "Franka control thread exited with an error. See log for details.");
  }
  return absl::OkStatus();
}

}  // namespace franka
}  // namespace intrinsic
