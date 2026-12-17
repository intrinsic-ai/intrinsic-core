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

#include "intrinsic/simulation/gazebo/plugins/grippers/actuated_gripper_plugin_connection.h"

#include <functional>
#include <string>
#include <utility>

#include "absl/cleanup/cleanup.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/substitute.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/hardware/gripper/service/proto/pinch_gripper_server.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::simulation {

namespace {

using PinchGripperCommand = ActuatedGripperConnection::PinchGripperCommand;
using PinchGripperStatus = ActuatedGripperConnection::PinchGripperStatus;
}  // namespace

ActuatedGripperConnection::ActuatedGripperConnection(
    const PinchGripperConfig& pinch_gripper_config,
    SetCommandCallback set_command)
    : pinch_gripper_config_(pinch_gripper_config),
      set_command_(std::move(set_command)) {}

absl::StatusOr<PinchGripperStatus> ActuatedGripperConnection::ExecuteCommand(
    const PinchGripperCommand& command, absl::Time deadline) {
  // Store the command and the flag indicating successful execution internally.
  // After releasing the mutex, these parameters can be modified through a
  // different member function and thread. After the mutex has been released,
  // Gazebo can notify the connection object about the successful execution.
  {
    absl::MutexLock lock(mutex_);
    command_executed_ = false;
    expected_command_id_ = command.command_id();
  }
  absl::Cleanup clear_expected_command_id = [this]() {
    absl::MutexLock lock(mutex_);
    expected_command_id_.reset();
  };

  // Set the command on the plugin. After this, the plugin will update the
  // gripper state in Gazebo. Keep `mutex_` unlocked while invoking the
  // caller-supplied `set_command_` callback to avoid deadlocking if it
  // re-enters `NotifyCommandExecuted()` or acquires a lock that is also held
  // while calling `NotifyCommandExecuted()` (which acquires `mutex_`).
  INTR_RETURN_IF_ERROR(set_command_(command));

  // Wait for the execution to terminate or for a time-out.
  const absl::Time start = absl::Now();
  {
    absl::MutexLock lock(mutex_);
    const bool completed =
        mutex_.AwaitWithDeadline(absl::Condition(&command_executed_), deadline);
    // Clear while still holding `mutex_` to avoid an extra lock acquisition on
    // return and to reject late notifications immediately on timeout.
    expected_command_id_.reset();
    std::move(clear_expected_command_id).Cancel();
    if (completed) {
      // `status_` is guarded by `mutex_`; returning by value copies it before
      // `lock` goes out of scope.
      return status_;
    }
  }
  const absl::Duration lock_duration = absl::Now() - start;
  return absl::DeadlineExceededError(absl::Substitute(
      "Failed to execute gripper command within deadline. Tried for $0 ms.",
      absl::ToDoubleMilliseconds(lock_duration)));
}

absl::Status ActuatedGripperConnection::SetCommand(
    const PinchGripperCommand& command) {
  return set_command_(command);
}

void ActuatedGripperConnection::NotifyCommandExecuted(
    const PinchGripperStatus& status) {
  absl::MutexLock lock(mutex_);
  // Ignore notifications when no ExecuteCommand() call is waiting or when the
  // notification's command_id does not match the in-flight command (for
  // example, a stale prior RPC command, or a GPIO command, which leaves
  // command_id unset at 0 in ActuatedGripperPlugin::OnCommandGpio(), arriving
  // while waiting on a non-zero command_id). Because
  // PinchGripperCommand.command_id is a non-optional proto3 int64 (see
  // intrinsic/hardware/gripper/gripper.proto), callers that omit command_id
  // also default to 0 and cannot be distinguished from other command_id == 0
  // commands.
  if (!expected_command_id_.has_value() ||
      status.command_id() != *expected_command_id_) {
    return;
  }
  status_ = status;
  command_executed_ = true;
  // Clear immediately so a later notification cannot overwrite `status_` before
  // ExecuteCommand() wakes up and reads it.
  expected_command_id_.reset();
}

PinchGripperStatus ActuatedGripperConnection::GetPinchGripperStatus() {
  absl::ReaderMutexLock lock(status_mutex_);
  return last_status_;
}

void ActuatedGripperConnection::SetPinchGripperStatus(
    const PinchGripperStatus& status) {
  absl::MutexLock lock(status_mutex_);
  last_status_ = status;
}

void ActuatedGripperConnection::Reset() {
  // This is a no-op.
}

const ::intrinsic_proto::gripper::PinchGripperConfig&
ActuatedGripperConnection::pinch_gripper_config() const {
  return pinch_gripper_config_;
}

const std::string& ActuatedGripperConnection::pinch_gripper_handle() const {
  return pinch_gripper_config_.name();
}

}  // namespace intrinsic::simulation
