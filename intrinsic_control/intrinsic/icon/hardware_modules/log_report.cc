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

#include "intrinsic/icon/hardware_modules/log_report.h"

#include <string>
#include <vector>

#include "absl/log/log.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/hardware_modules/robot_control_box_setup_service.pb.h"

namespace intrinsic::icon {

void LogReport::LogInfo(const absl::string_view message) {
  ::intrinsic_proto::icon::SetupLogMessage log_message{};
  log_message.set_message(message);
  log_message.set_severity(::intrinsic_proto::icon::SetupLogMessage::INFO);
  log_messages_.push_back(log_message);
  LOG(INFO) << message;
}

void LogReport::LogWarning(const absl::string_view message) {
  ::intrinsic_proto::icon::SetupLogMessage log_message{};
  log_message.set_message(message);
  log_message.set_severity(::intrinsic_proto::icon::SetupLogMessage::WARNING);
  log_messages_.push_back(log_message);
  LOG(WARNING) << message;
}

void LogReport::LogError(const absl::string_view message) {
  ::intrinsic_proto::icon::SetupLogMessage log_message{};
  log_message.set_message(message);
  log_message.set_severity(::intrinsic_proto::icon::SetupLogMessage::ERROR);
  log_messages_.push_back(log_message);
  LOG(ERROR) << message;
}

bool LogReport::HasErrors() const {
  for (const auto& log_message : log_messages_) {
    if (IsError(log_message)) {
      return true;
    }
  }
  return false;
}

const std::vector<::intrinsic_proto::icon::SetupLogMessage>&
LogReport::GetLogMessages() const {
  return log_messages_;
}

std::vector<std::string> LogReport::GetErrorMessages() const {
  std::vector<std::string> error_messages = {};
  for (const auto& log_message : log_messages_) {
    if (IsError(log_message)) {
      error_messages.push_back(log_message.message());
    }
  }
  return error_messages;
}

void LogReport::Append(const LogReport& other) {
  if (&other != this) {
    log_messages_.insert(log_messages_.end(), other.log_messages_.begin(),
                         other.log_messages_.end());
  }
}

bool LogReport::IsError(
    const ::intrinsic_proto::icon::SetupLogMessage& log_message) {
  // Warnings are not considered errors.
  return log_message.severity() ==
         ::intrinsic_proto::icon::SetupLogMessage::ERROR;
}

}  // namespace intrinsic::icon
