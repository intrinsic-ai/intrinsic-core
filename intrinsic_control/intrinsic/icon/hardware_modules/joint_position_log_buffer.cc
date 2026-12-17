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

#include "intrinsic/icon/hardware_modules/joint_position_log_buffer.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/common/topic_names.h"
#include "intrinsic/icon/interprocess/lockable_binary_futex.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_macro.h"
#include "intrinsic/kinematics/types/joint_state.h"
#include "intrinsic/logging/data_logger_client.h"
#include "intrinsic/logging/log_item_builder.h"
#include "intrinsic/logging/proto/context.pb.h"
#include "intrinsic/logging/proto/log_item.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::icon {

constexpr absl::string_view kPartName = "arm";

JointPositionLogBuffer::JointPositionLogBuffer(size_t capacity, size_t ndof,
                                               absl::string_view resource_name)
    : buffer_(capacity), kNDof(ndof), kResourceName(resource_name) {}

RealtimeStatus JointPositionLogBuffer::Insert(
    absl::Time timestamp, absl::Span<const double> position,
    absl::Span<const double> sensed_position) {
  JointStateP commanded, sensed;
  INTRINSIC_RT_RETURN_IF_ERROR(commanded.SetSize(kNDof));
  INTRINSIC_RT_RETURN_IF_ERROR(sensed.SetSize(kNDof));
  if (position.size() != kNDof) {
    return InternalError(RealtimeStatus::StrCat(
        "Position command has wrong number of degrees of freedom: ",
        position.size(), " instead of ", kNDof));
  }
  if (sensed_position.size() != kNDof) {
    return InternalError(RealtimeStatus::StrCat(
        "Sensed position has wrong number of degrees of freedom: ",
        sensed_position.size(), " instead of ", kNDof));
  }
  commanded.position = eigenmath::VectorNd::Map(position.data(), kNDof);
  sensed.position = eigenmath::VectorNd::Map(sensed_position.data(), kNDof);

  Record record{.timestamp = timestamp,
                .state = std::move(commanded),
                .sensed_position = std::move(sensed)};

  if (buffer_mutex_.TryLock()) {
    if (buffer_.Full()) {
      auto value = buffer_.reader()->Front();
      if (!value) {
        // This should never happen.
        INTRINSIC_RT_RETURN_IF_ERROR(buffer_mutex_.Unlock());
        return InternalError("Buffer is full but the front value is null");
      }
      buffer_.reader()->DropFront();
    }

    if (!buffer_.writer()->Insert(record)) {
      INTRINSIC_RT_RETURN_IF_ERROR(buffer_mutex_.Unlock());
      return intrinsic::icon::InternalError(
          "Failed to insert position command into "
          "buffer.");
    }

    INTRINSIC_RT_RETURN_IF_ERROR(buffer_mutex_.Unlock());
  } else {
    return intrinsic::icon::UnavailableError("Log buffer is currently in use.");
  }

  return OkStatus();
}

absl::Status JointPositionLogBuffer::LogCompleteBuffer() {
  // Copy the buffer to a vector to keep the time where the lock is held to a
  // minimum.
  std::vector<Record> records;
  {
    BinaryFutexLock lock(&buffer_mutex_);
    const size_t num_records = buffer_.Size();
    records.reserve(num_records);

    for (size_t i = 0; i < num_records; ++i) {
      records.emplace_back(std::move(*buffer_.reader()->Front()));
      buffer_.reader()->DropFront();
    }
  }

  INTR_ASSIGN_OR_RETURN(std::string topic,
                        TopicNameForRobotStatus(kResourceName));

  intrinsic_proto::data_logger::Context context;
  context.set_skill_id(intrinsic::data_logger::GenerateUid());
  LOG(INFO) << "Logging position buffer to topic: " << topic
            << " with skill_id : " << context.skill_id()
            << " and size: " << records.size();

  for (const Record& record : records) {
    const intrinsic::JointStateP& joint_position = record.state;

    intrinsic_proto::icon::RobotStatus robot_status;
    const int64_t timestamp_ns = absl::ToUnixNanos(record.timestamp);
    // `record->timestamp` is the wall clock timestamp which is needed to
    // synchronize the data with the other ICON logs. `timestamp_ns` is set to
    // the same value because the logger needs a timestamp to process the
    // items and the ICON timestamp_ns is not accessible in the hardware module.
    robot_status.set_timestamp_ns(timestamp_ns);
    robot_status.set_wall_clock_timestamp_ns(timestamp_ns);
    intrinsic_proto::icon::PartStatus part_status;
    part_status.set_timestamp_ns(timestamp_ns);
    for (int i = 0; i < kNDof; ++i) {
      intrinsic_proto::icon::PartJointState part_joint_state;
      part_joint_state.set_position_commanded_last_cycle(
          joint_position.position(i));
      part_joint_state.set_position_sensed(record.sensed_position.position(i));
      *part_status.add_joint_states() = part_joint_state;
    }
    robot_status.mutable_status_map()->insert(
        {std::string(kPartName), part_status});

    intrinsic_proto::data_logger::LogItem log_item =
        intrinsic::data_logger::Builder::From(robot_status)
            .WithEventSource(topic)
            .WithContext(context)
            .Item();
    intrinsic::data_logger::LogAsync(log_item);
  }
  return absl::OkStatus();
}

}  // namespace intrinsic::icon
