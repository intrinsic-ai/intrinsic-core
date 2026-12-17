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

#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packet_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/stream_motion_server_adapter.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"

namespace fanuc {
namespace {

// Minimum supported control frequency (1 s period), which also bounds how long
// `Stop()` can wait for an in-flight UDP poll to time out.
constexpr double kMinControlFrequencyHz = 1.0;
// Maximum supported control frequency (1 ms sampling period, matching the
// integer millisecond `sampling_rate` field in controller configuration). On a
// non-realtime-patched machine, running at a much lower control frequency is
// necessary so OS scheduling jitter does not outpace the cycle period.
constexpr double kMaxControlFrequencyHz = 1000.0;

}  // namespace

absl::Status FakeStreamMotionServer::ValidateConfig(const Config& config) {
  if (!std::isfinite(config.control_frequency_hz) ||
      config.control_frequency_hz < kMinControlFrequencyHz ||
      config.control_frequency_hz > kMaxControlFrequencyHz) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Control frequency must be in [", kMinControlFrequencyHz, ", ",
        kMaxControlFrequencyHz, "] Hz, got: ", config.control_frequency_hz));
  }
  if (config.num_dof == 0 || config.num_dof > stream_motion::kMaxAxisNumber) {
    return absl::InvalidArgumentError(
        absl::StrCat("num_dof must be in [1, ", stream_motion::kMaxAxisNumber,
                     "], got: ", config.num_dof));
  }
  return absl::OkStatus();
}

FakeStreamMotionServer::FakeStreamMotionServer(const Config& config)
    : stream_motion::StreamMotionServerAdapter{config.host_ip, config.port,
                                               config.receive_timeout},
      config_(config) {}

FakeStreamMotionServer::~FakeStreamMotionServer() { Stop().IgnoreError(); }

absl::Status FakeStreamMotionServer::Start() {
  if (server_thread_.joinable()) {
    return absl::FailedPreconditionError("Server is already running.");
  }
  server_thread_ = intrinsic::Thread(
      [this](intrinsic::StopToken stop) { ServerLoop(stop); });
  return absl::OkStatus();
}

absl::Status FakeStreamMotionServer::Stop() {
  // The UDPServer destructor closes the socket.
  if (server_thread_.joinable()) {
    server_thread_.request_stop();
    server_thread_.join();
  }
  return absl::OkStatus();
}

uint32_t FakeStreamMotionServer::ComputeStatusTimestampMs(
    uint32_t sequence_number) const {
  // Safe guard against invalid/zero frequencies.
  if (config_.control_frequency_hz <= 0.0) {
    return 0;
  }
  // Handle wrap-around of uint32_t.
  constexpr double kUint32Modulus =
      static_cast<double>(std::numeric_limits<uint32_t>::max()) + 1.0;
  const double timestamp_ms = static_cast<double>(sequence_number) * 1000.0 /
                              config_.control_frequency_hz;
  return static_cast<uint32_t>(std::fmod(timestamp_ms, kUint32Modulus));
}

uint8_t FakeStreamMotionServer::CreateStatusByte(
    stream_motion::Status status) const {
  // First bit is set if Stream Motion is active. This bit is always true,
  // except for the last packet.
  status.SetWaitingForCommandPacket(stream_motion_active_);
  // `SYSRDY` start is always true in our fake server.
  status.SetSystemReady(true);
  return status.ToByte();
}

absl::Status FakeStreamMotionServer::CheckAndUpdateCommandSequenceNumber(
    uint32_t sequence_no) {
  absl::Status status = absl::OkStatus();
  if (previous_command_sequence_number_.has_value()) {
    const auto expected_command_sequence_number =
        previous_command_sequence_number_.value() + 1;
    if (sequence_no != expected_command_sequence_number) {
      status = absl::InvalidArgumentError(absl::StrCat(
          "Command sequence number is not as expected: ", sequence_no,
          ", expected: ", expected_command_sequence_number));
    }
  }
  previous_command_sequence_number_ = sequence_no;
  return status;
}

absl::Duration FakeStreamMotionServer::CycleDuration() const {
  return absl::Seconds(1.0 / config_.control_frequency_hz);
}

void FakeStreamMotionServer::ResetPendingCycleStatus() {
  command_received_this_cycle_ = false;
  position_changed_this_cycle_ = false;
}

absl::Status FakeStreamMotionServer::StartStatusOutput() {
  LOG(INFO) << "Received init packet.";
  status_output_started_ = true;
  ResetSequenceNumber();
  previous_command_sequence_number_.reset();
  expecting_commands_ = false;
  ResetPendingCycleStatus();
  next_status_send_time_ = absl::Now() + CycleDuration();
  return SendStatusResponse();
}

void FakeStreamMotionServer::UpdateCommandStatus(
    const bool position_changed,
    const stream_motion::LastCommand is_last_command) {
  if (!expecting_commands_) {
    LOG(INFO) << "Received first command packet.";
  }
  expecting_commands_ = true;
  last_command_received_time_ = absl::Now();
  command_received_this_cycle_ = true;
  // Latch motion in case multiple commands arrive in one cycle.
  position_changed_this_cycle_ =
      position_changed_this_cycle_ || position_changed;
  HandleLastCommandFlag(is_last_command);
}

void FakeStreamMotionServer::ServerLoop(intrinsic::StopToken& stop) {
  LOG(INFO) << "FakeStreamMotionServer started on " << config_.host_ip << ":"
            << config_.port;
  const absl::Duration cycle_duration = CycleDuration();

  while (!stop.stop_requested()) {
    const absl::Time cycle_start = absl::Now();
    const bool status_output_started = status_output_started_;
    if (!status_output_started || cycle_start < next_status_send_time_) {
      const absl::Duration remaining =
          status_output_started ? next_status_send_time_ - cycle_start
                                : cycle_duration;
      const absl::Status status = HandleRequest(remaining);
      LOG_IF_EVERY_N_SEC(ERROR,
                         !status.ok() && !absl::IsDeadlineExceeded(status), 5)
          << "Failed to handle request: " << status.message();
      continue;
    }

    if (expecting_commands_ && !command_received_this_cycle_ &&
        cycle_start - last_command_received_time_ >= config_.receive_timeout) {
      LOG(INFO) << "Failed to receive packet within " << config_.receive_timeout
                << " even though Stream Motion is actively expected to receive "
                   "commands.";
      expecting_commands_ = false;
    }

    // Publish cycle telemetry.
    stream_motion::Status status;
    status.SetCommandPacketReceived(command_received_this_cycle_);
    status.SetRobotMoving(position_changed_this_cycle_);
    const absl::Status send_status = SendStatusResponse(status);
    LOG_IF_EVERY_N_SEC(ERROR, !send_status.ok(), 5)
        << "Failed to send status telemetry: " << send_status.message();

    ResetPendingCycleStatus();
    next_status_send_time_ += cycle_duration;
  }
  LOG(INFO) << "FakeStreamMotionServer stopped.";
}

absl::Status FakeStreamMotionServer::HandleStatusOutputStop(
    const stream_motion::StatusOutputStopPacket& request) {
  LOG(INFO) << "Received end packet.";
  status_output_started_ = false;
  StopStreamMotion();
  expecting_commands_ = false;
  ResetPendingCycleStatus();
  return SendStatusResponse();
}

absl::Status FakeStreamMotionServer::HandleLimitsGet(
    const stream_motion::LimitsGetRequestPacket& request) {
  stream_motion::LimitsGetResponsePacket response;
  response.pkt_type = request.pkt_type;
  response.version = request.version;
  response.axis_number = request.axis_number;
  const uint32_t axis_number = request.axis_number.Load() - 1;
  INTR_RET_CHECK_LT(axis_number, config_.num_dof);
  response.limit_type = request.limit_type;
  const auto limit_type = response.limit_type;
  response.v_max = config_.limits.max_tcp_speed;

  for (size_t i = 0; i < stream_motion::kNumLimitValues; ++i) {
    switch (limit_type.Load()) {
      case stream_motion::LimitType::kVelocity:
        response.limit_value_no_payload[i] = static_cast<float>(
            config_.limits.zero_payload_limits[i].max_velocity[axis_number]);
        response.limit_value_max_payload[i] = static_cast<float>(
            config_.limits.max_payload_limits[i].max_velocity[axis_number]);
        break;
      case stream_motion::LimitType::kAcceleration:
        response.limit_value_no_payload[i] =
            static_cast<float>(config_.limits.zero_payload_limits[i]
                                   .max_acceleration[axis_number]);
        response.limit_value_max_payload[i] = static_cast<float>(
            config_.limits.max_payload_limits[i].max_acceleration[axis_number]);
        break;
      case stream_motion::LimitType::kJerk:
        response.limit_value_no_payload[i] = static_cast<float>(
            config_.limits.zero_payload_limits[i].max_jerk[axis_number]);
        response.limit_value_max_payload[i] = static_cast<float>(
            config_.limits.max_payload_limits[i].max_jerk[axis_number]);
        break;
    }
  }
  response.intermediate_check_time = static_cast<uint32_t>(
      absl::ToInt64Seconds(config_.limits.check_interval));
  return server_.SendPacket(response);
}

void FakeStreamMotionServer::HandleLastCommandFlag(
    const stream_motion::LastCommand is_last_command) {
  if (is_last_command == stream_motion::LastCommand::kTrue) {
    LOG(INFO) << "Received last command packet.";
    StopStreamMotion();
    expecting_commands_ = false;
  }
}

std::array<intrinsic::JointLimits, stream_motion::kNumLimitValues>
FakeStreamMotionServer::MakeLimits(size_t num_dof, double min_vel,
                                   double min_acc, double min_jerk,
                                   double max_vel, double max_acc,
                                   double max_jerk) {
  std::array<intrinsic::JointLimits, stream_motion::kNumLimitValues> limits;
  for (size_t i = 0; i < limits.size(); ++i) {
    // Substract 1 from number of buckets so that first bucket is 100% and last
    // bucket is 0%.
    const double bucket_percent =
        static_cast<double>(stream_motion::kNumLimitValues - 1 - i) /
        (stream_motion::kNumLimitValues - 1);
    limits[i].max_velocity.setConstant(
        num_dof, min_vel + bucket_percent * (max_vel - min_vel));
    limits[i].max_acceleration.setConstant(
        num_dof, min_acc + bucket_percent * (max_acc - min_acc));
    limits[i].max_jerk.setConstant(
        num_dof, min_jerk + bucket_percent * (max_jerk - min_jerk));
  }
  return limits;
}

}  // namespace fanuc
