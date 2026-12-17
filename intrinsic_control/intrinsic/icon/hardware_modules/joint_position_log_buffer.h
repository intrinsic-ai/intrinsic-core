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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_JOINT_POSITION_LOG_BUFFER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_JOINT_POSITION_LOG_BUFFER_H_

#include <cstddef>
#include <string>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/interprocess/lockable_binary_futex.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/kinematics/types/joint_state.h"
#include "intrinsic/platform/common/buffers/rt_queue.h"
namespace intrinsic::icon {

class JointPositionLogBuffer {
 public:
  // Creates a new log buffer with the given capacity and number of degrees of
  // freedom. Call `StartUpIntrinsicLoggerViaGrpc` once before calling
  // LogCompleteBuffer.
  // The `resource_name` is used in the topic name. It should clearly identify
  // the hardware module.
  JointPositionLogBuffer(size_t capacity, size_t ndof,
                         absl::string_view resource_name)
      INTRINSIC_NON_REALTIME_ONLY;

  // Insert a new position into the buffer. Drops the oldest position if the
  // buffer is full.
  // Fails if the buffer is accessed in another thread already. This is expected
  // to happen if LogCompleteBuffer is called simultaneously.
  RealtimeStatus Insert(
      absl::Time timestamp, absl::Span<const double> position_command,
      absl::Span<const double> sensed_position) INTRINSIC_CHECK_REALTIME_SAFE;

  // Sends the contents of the buffer to the data logger.
  absl::Status LogCompleteBuffer() INTRINSIC_NON_REALTIME_ONLY;

 private:
  struct Record {
    // Timestamp of when the position command was received.
    absl::Time timestamp;
    // Position command.
    intrinsic::JointStateP state;
    // Sensed position.
    intrinsic::JointStateP sensed_position;
  };
  mutable icon::LockableBinaryFutex buffer_mutex_;
  RealtimeQueue<Record> buffer_ ABSL_GUARDED_BY(buffer_mutex_);
  const size_t kNDof;
  const std::string kResourceName;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_JOINT_POSITION_LOG_BUFFER_H_
