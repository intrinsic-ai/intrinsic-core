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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_CLIENT_FACTORY_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_CLIENT_FACTORY_H_

#include <cstdint>
#include <memory>
#include <string>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/testing/realtime_annotations.h"

namespace fanuc::stream_motion {

class StreamMotionClientFactory {
 public:
  // Factory for instantiating Stream Motion client implementation from the
  // given protocol version.
  static absl::StatusOr<std::unique_ptr<StreamMotionClientInterface>> Create(
      const std::string& controller_ip, uint16_t port, absl::Duration timeout,
      intrinsic_proto::icon::FanucConfig::StreamMotionProtocol protocol)
      INTRINSIC_NON_REALTIME_ONLY;
};

}  // namespace fanuc::stream_motion

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_STREAM_MOTION_STREAM_MOTION_CLIENT_FACTORY_H_
