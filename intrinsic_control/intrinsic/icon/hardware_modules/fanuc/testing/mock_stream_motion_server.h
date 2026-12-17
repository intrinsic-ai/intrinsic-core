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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_MOCK_STREAM_MOTION_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_MOCK_STREAM_MOTION_SERVER_H_

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/stream_motion_server_adapter.h"

namespace fanuc::stream_motion {

// Mock for a Stream Motion server.
class MockStreamMotionServer : public StreamMotionServerAdapter {
 public:
  using StreamMotionServerAdapter::StreamMotionServerAdapter;

  // Register mock methods for handling individual packets.
  MOCK_METHOD(absl::Status, HandleStrictStatusOutputStart,
              (const StrictStatusOutputStartPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleStrictCommandSinglePrecision,
              (const StrictCommandSinglePrecisionPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleStatusOutputStop,
              (const StatusOutputStopPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleLimitsGet,
              (const LimitsGetRequestPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleCurrentCommandPosition,
              (const CurrentCommandPositionRequestPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleStrictCommandDoublePrecision,
              (const StrictCommandDoublePrecisionPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleVersionNumberGet,
              (const VersionNumberGetPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleControllerConfigurationGet,
              (const ControllerConfigurationGetPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleControllerConfigurationSet,
              (const ControllerConfigurationSetPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleAutoClampedStatusOutputStart,
              (const AutoClampedStatusOutputStartPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleAutoClampedCommand,
              (const AutoClampedCommandPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleGpioConfigurationSet,
              (const GpioConfigurationSetRequestPacket& packet), (override));
  MOCK_METHOD(absl::Status, HandleForceSensorConfigurationSet,
              (const ForceSensorConfigurationSetPacket& packet), (override));
  // Make server visible for testing purposes.
  using StreamMotionServerAdapter::server_;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_MOCK_STREAM_MOTION_SERVER_H_
