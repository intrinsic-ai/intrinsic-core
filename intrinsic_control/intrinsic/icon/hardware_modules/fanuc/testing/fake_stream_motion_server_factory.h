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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FAKE_STREAM_MOTION_SERVER_FACTORY_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FAKE_STREAM_MOTION_SERVER_FACTORY_H_

#include <memory>

#include "absl/status/statusor.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"

namespace fanuc {

class FakeStreamMotionServerFactory {
 public:
  // Factory for instantiating a fake Stream Motion server implementation from
  // the given protocol version.
  static absl::StatusOr<std::unique_ptr<FakeStreamMotionServer>> Create(
      const FakeStreamMotionServer::Config& config,
      intrinsic_proto::icon::FanucConfig::StreamMotionProtocol protocol);
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FAKE_STREAM_MOTION_SERVER_FACTORY_H_
