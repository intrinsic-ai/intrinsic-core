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

#include "intrinsic/icon/hardware_modules/fanuc/testing/fake_stream_motion_server_factory.h"

#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/auto_clamping_protocol_fake_stream_motion_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/strict_protocol_fake_stream_motion_server.h"
#include "intrinsic/util/status/status_macros.h"

namespace fanuc {

absl::StatusOr<std::unique_ptr<FakeStreamMotionServer>>
FakeStreamMotionServerFactory::Create(
    const FakeStreamMotionServer::Config& config,
    const intrinsic_proto::icon::FanucConfig::StreamMotionProtocol protocol) {
  switch (protocol) {
    case intrinsic_proto::icon::FanucConfig::STRICT_STREAM_MOTION_PROTOCOL: {
      INTR_ASSIGN_OR_RETURN(
          auto server, StrictProtocolFakeStreamMotionServer::Create(config));
      return server;
    }
    case intrinsic_proto::icon::FanucConfig::
        AUTO_CLAMPING_STREAM_MOTION_PROTOCOL: {
      INTR_ASSIGN_OR_RETURN(
          auto server,
          AutoClampingProtocolFakeStreamMotionServer::Create(config));
      return server;
    }
    default: {
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported protocol type '", protocol,
                       "' passed to fake Stream Motion server factory."));
    }
  }
}

}  // namespace fanuc
