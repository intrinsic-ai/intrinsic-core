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

#ifndef INTRINSIC_SIMULATION_GAZEBO_GZ_TRANSPORT_ENV_H_
#define INTRINSIC_SIMULATION_GAZEBO_GZ_TRANSPORT_ENV_H_

#include <string_view>

namespace intrinsic::simulation {

// Configures gz-transport environment variables for the active transport
// implementation.
//
// If GZ_TRANSPORT_IMPLEMENTATION is unset or empty, it is set to
// `preferred_impl` (if non-empty) or the default implementation ("zeromq").
// Existing non-empty GZ_TRANSPORT_IMPLEMENTATION values are preserved (logging
// a warning if they differ from a non-empty `preferred_impl`).
//
// When "zenoh" is active and neither GZ_TRANSPORT_ZENOH_CONFIG_OVERRIDE nor
// ZENOH_CONFIG is set, configures GZ_TRANSPORT_ZENOH_CONFIG_OVERRIDE with
// appropriate defaults for the current environment (Kubernetes client mode via
// zenoh-router, or loopback-only peer mode without shared memory locally and
// under tests). For non-Zenoh implementations, Zenoh overrides are left
// untouched.
//
// Must be called before any gz::transport::Node is constructed in the process.
void InitGzTransportEnvironment(std::string_view preferred_impl = "");

}  // namespace intrinsic::simulation

#endif  // INTRINSIC_SIMULATION_GAZEBO_GZ_TRANSPORT_ENV_H_
