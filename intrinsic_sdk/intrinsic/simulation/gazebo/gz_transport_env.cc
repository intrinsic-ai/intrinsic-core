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

#include "intrinsic/simulation/gazebo/gz_transport_env.h"

#include <cstdlib>
#include <string>
#include <string_view>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/str_format.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_config.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_helpers.h"

namespace intrinsic::simulation {
namespace {

// Default gz-transport implementation when GZ_TRANSPORT_IMPLEMENTATION is unset
// and no preferred implementation is provided by the caller.
constexpr char kDefaultGzTransportImplementation[] = "zeromq";

// Disable Zenoh shared memory in local runs, tests, and Kubernetes:
// - Locally and in test runners, loopback-only multicast avoids LAN cross-talk
//   and disabling SHM avoids exhausting the 64 MiB container RLIMIT_MEMLOCK /
//   /dev/shm budget (48 MiB pool per session) across sequential subprocesses.
// - In Kubernetes, shared memory cannot cross pod IPC namespaces and would
//   similarly consume 48 MiB of the default 64 MiB /dev/shm budget per pod.
constexpr char kDefaultLocalZenohConfigOverride[] =
    "scouting/multicast/interface=\"127.0.0.1\";"
    "listen/endpoints=[\"tcp/127.0.0.1:0\"];"
    "transport/shared_memory/enabled=false";

bool HasNonEmptyEnv(const char* name) {
  const char* val = std::getenv(name);
  return val != nullptr && val[0] != '\0';
}

}  // namespace

void InitGzTransportEnvironment(std::string_view preferred_impl) {
  std::string active_impl;
  const char* impl_env = std::getenv("GZ_TRANSPORT_IMPLEMENTATION");
  if (impl_env == nullptr || impl_env[0] == '\0') {
    active_impl =
        std::string(preferred_impl.empty() ? kDefaultGzTransportImplementation
                                           : preferred_impl);
    setenv("GZ_TRANSPORT_IMPLEMENTATION", active_impl.c_str(), /*replace=*/1);
  } else {
    active_impl = impl_env;
    if (!preferred_impl.empty() && active_impl != preferred_impl) {
      LOG(WARNING) << "GZ_TRANSPORT_IMPLEMENTATION is set to '" << active_impl
                   << "', which differs from requested '" << preferred_impl
                   << "'; keeping environment value.";
    }
  }
  if (active_impl != "zenoh") {
    return;
  }
  if (HasNonEmptyEnv("GZ_TRANSPORT_ZENOH_CONFIG_OVERRIDE") ||
      HasNonEmptyEnv("ZENOH_CONFIG")) {
    return;
  }
  // Check RunningUnderTest() alongside RunningInKubernetes() (matching
  // GetZenohPeerConfig()) so Bazel tests running inside a Kubernetes pod or
  // CI runner use loopback mode instead of trying to reach a cluster router.
  if (RunningInKubernetes() && !RunningUnderTest()) {
    std::string router = absl::GetFlag(FLAGS_zenoh_router);
    if (router.empty()) {
      router = kDefaultZenohRouter;
    }
    std::string override_str = absl::StrFormat(
        "mode=\"client\";connect/endpoints=[\"%s\"];"
        "connect/timeout_ms=10000;"
        "scouting/multicast/enabled=false;"
        "transport/shared_memory/enabled=false",
        router);
    LOG(INFO) << "Configuring gz-transport Zenoh override for Kubernetes: "
              << override_str;
    setenv("GZ_TRANSPORT_ZENOH_CONFIG_OVERRIDE", override_str.c_str(),
           /*replace=*/1);
  } else {
    LOG(INFO) << "Configuring gz-transport Zenoh override for local/test mode: "
              << kDefaultLocalZenohConfigOverride;
    setenv("GZ_TRANSPORT_ZENOH_CONFIG_OVERRIDE",
           kDefaultLocalZenohConfigOverride, /*replace=*/1);
  }
}

}  // namespace intrinsic::simulation
