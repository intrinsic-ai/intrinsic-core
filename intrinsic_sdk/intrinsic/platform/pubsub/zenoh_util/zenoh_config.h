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

#ifndef INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_CONFIG_H_
#define INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_CONFIG_H_

#include <fstream>
#include <ios>
#include <iostream>
#include <string>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/string_view.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_helpers.h"

ABSL_DECLARE_FLAG(std::string, zenoh_router);

namespace intrinsic {

inline constexpr absl::string_view kDefaultZenohRouter =
    "tcp/zenoh-router.app-intrinsic-base.svc.cluster.local:7447";

// The ZenohConfig object holds the state variables that are potentially
// adjusted when the config is generated: the "connect" endpoint, which can be
// used to adjust the IP:port of the Zenoh router that this Zenoh peer tries to
// connect to, the "listen" endpoint, which can be used to limit which
// interface, if any, that Zenoh will listen on for incoming connections, and
// the "mode" (peer or client). It is important in some test environments to be
// able to disable listening. This is detected and handled appropriately in the
// GetZenohPeerConfig() implementation.

class ZenohConfig {
 public:
  enum class Mode {
    kPeer,
    kClient,
  };

  std::string GenerateJsonString() const;

  void set_connect_endpoint(absl::string_view endpoint) {
    connect_endpoint_ = endpoint;
  }

  void set_listen_endpoint(absl::string_view endpoint) {
    listen_endpoint_ = endpoint;
  }

  void set_mode(Mode mode) { mode_ = mode; }

 private:
  std::string connect_endpoint_{kDefaultZenohRouter};
  std::string listen_endpoint_ = "tcp/0.0.0.0:0";
  Mode mode_ = Mode::kPeer;
};

// GetZenohPeerConfig() uses a ZenohConfig instance to generate a JSON string
// that is appropriate for the runtime environment and which uses the
// requested connect and listen endpoints in env vars or absl flags.

std::string GetZenohPeerConfig(absl::string_view router_override = "");

}  // namespace intrinsic

#endif  // INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_CONFIG_H_
