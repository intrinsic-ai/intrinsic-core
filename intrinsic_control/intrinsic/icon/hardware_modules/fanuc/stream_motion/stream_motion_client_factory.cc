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

#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_client_factory.h"

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/auto_clamping_protocol_stream_motion_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/strict_protocol_stream_motion_client.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc::stream_motion {

absl::StatusOr<std::unique_ptr<StreamMotionClientInterface>>
StreamMotionClientFactory::Create(
    const std::string& controller_ip, const uint16_t port,
    const absl::Duration timeout,
    const intrinsic_proto::icon::FanucConfig::StreamMotionProtocol protocol) {
  switch (protocol) {
    case intrinsic_proto::icon::FanucConfig::STRICT_STREAM_MOTION_PROTOCOL: {
      INTR_ASSIGN_OR_RETURN(
          auto client, StrictProtocolStreamMotionClient::Create(controller_ip,
                                                                port, timeout));
      return client;
    }
    case intrinsic_proto::icon::FanucConfig::
        AUTO_CLAMPING_STREAM_MOTION_PROTOCOL: {
      INTR_ASSIGN_OR_RETURN(auto client,
                            AutoClampingProtocolStreamMotionClient::Create(
                                controller_ip, port, timeout));
      return client;
    }
    default: {
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported client type '", protocol,
                       "' passed to Stream Motion client factory."));
    }
  }
}

}  // namespace fanuc::stream_motion
