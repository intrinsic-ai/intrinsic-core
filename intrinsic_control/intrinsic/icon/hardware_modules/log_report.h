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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_LOG_REPORT_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_LOG_REPORT_H_

#include <string>
#include <vector>

#include "absl/strings/string_view.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"

namespace intrinsic::icon {

// Logs the messages using absl logging and also keeps track of the log messages
// using the SetupLogMessage proto. This is used to report the status of the
// verification and setup of the robot control box and transfer this information
// to the caller.
// This class is not thread-safe.
class LogReport {
 public:
  void LogInfo(absl::string_view message);
  void LogWarning(absl::string_view message);
  void LogError(absl::string_view message);

  // Returns true if there are any errors or fatal messages are present.
  [[nodiscard]] bool HasErrors() const;

  // Returns the internally stored log messages.
  const std::vector<::intrinsic_proto::icon::SetupLogMessage>& GetLogMessages()
      const;

  // Filter the error messages from the log messages and return their error
  // messages.
  std::vector<std::string> GetErrorMessages() const;

  // Append the log messages from the other log report to this log report.
  void Append(const LogReport& other);

 private:
  // Returns true if the log message has error or fatal severity.
  [[nodiscard]] static bool IsError(
      const ::intrinsic_proto::icon::SetupLogMessage& log_message);

  std::vector<::intrinsic_proto::icon::SetupLogMessage> log_messages_;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_LOG_REPORT_H_
