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

#include "intrinsic/platform/pubsub/zenoh_util/zenoh_config.h"

#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

#include "absl/flags/flag.h"

ABSL_FLAG(std::string, zenoh_router, "",
          "Override the default Zenoh connection to PROTOCOL/HOSTNAME:PORT");

namespace intrinsic {

/*****************************************************************************
The default values for the ZenohConfig will produce the following JSON
output from ZenohConfig::GenerateJsonString(). This JSON is created
programmatically to allow for adjustments to the connect and listen
endpoints.

{
  "connect": {
    "endpoints": ["tcp/zenoh-router.app-intrinsic-base.svc.cluster.local:7447"]
  },
  "imw": {
    "introspection": {
      "enable": true
    }
  },
  "listen": {
    "endpoints": ["tcp/0.0.0.0:0"]
  },
  "mode": "peer",
  "plugins": {},
  "scouting": {
    "multicast": { "enabled": false },
    "gossip": {
      "enabled": true,
      "multihop": false,
      "autoconnect": { "peer": ["peer", "router"] }
    }
  },
  "transport": {
    "shared_memory": {
      "enabled": false
    }
  }
}
*****************************************************************************/

std::string ZenohConfig::GenerateJsonString() const {
  nlohmann::json j;

  nlohmann::json connect_endpoints = nlohmann::json::array();
  if (!connect_endpoint_.empty()) {
    connect_endpoints.push_back(connect_endpoint_);
  }
  j["connect"]["endpoints"] = connect_endpoints;

  j["imw"]["introspection"]["enable"] = true;

  nlohmann::json listen_endpoints = nlohmann::json::array();
  if (!listen_endpoint_.empty()) {
    listen_endpoints.push_back(listen_endpoint_);
  }
  j["listen"]["endpoints"] = listen_endpoints;
  j["scouting"]["multicast"]["enabled"] = false;

  if (mode_ == Mode::kClient) {
    j["mode"] = "client";
    j["scouting"]["gossip"]["enabled"] = false;
    j["connect"]["timeout_ms"] = -1;
  } else {
    j["mode"] = "peer";
    j["scouting"]["gossip"]["enabled"] = true;
    j["scouting"]["gossip"]["multihop"] = false;
    j["scouting"]["gossip"]["autoconnect"]["peer"] = {"peer", "router"};
  }

  j["plugins"] = nlohmann::json::object();
  j["transport"]["shared_memory"]["enabled"] = false;

  return j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

// GetZenohPeerConfig is a global function for compatibility with existing
// code. It uses the ZenohConfig class to generate a JSON string, adjusting the
// endpoints as requested by env vars.
//
// The router_override parameter is used because when this C++ code is called
// from Go binaries via CGO, the Abseil flags (like FLAGS_zenoh_router) are
// not parsed and remain empty. The Go binary must parse its own flags and
// pass the override value explicitly.
std::string GetZenohPeerConfig(absl::string_view router_override) {
  ZenohConfig config;

  if (RunningUnderTest()) {
    config.set_listen_endpoint({});
  } else if (const char* allowed_ip = getenv("ALLOWED_PUBSUB_IPv4");
             allowed_ip != nullptr) {
    // ALLOWED_PUBSUB_IPv4 is set - enabling listening on that IP address.
    config.set_listen_endpoint(absl::StrFormat("tcp/%s:0", allowed_ip));
  } else if (RunningInKubernetes()) {
    config.set_listen_endpoint({});
    config.set_mode(ZenohConfig::Mode::kClient);
  }

  // If requested by the zenoh_router flag or override parameter, try to alter
  // the default router connection endpoint defaults
  if (!router_override.empty()) {
    config.set_connect_endpoint(router_override);
  } else if (!absl::GetFlag(FLAGS_zenoh_router).empty()) {
    config.set_connect_endpoint(absl::GetFlag(FLAGS_zenoh_router));
  }
  return config.GenerateJsonString();
}

}  // namespace intrinsic
