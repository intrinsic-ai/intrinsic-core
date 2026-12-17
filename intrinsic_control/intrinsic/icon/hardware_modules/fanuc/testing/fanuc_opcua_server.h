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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_OPCUA_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_OPCUA_SERVER_H_

#include <cstdint>
#include <memory>

#include "absl/status/statusor.h"
#include "intrinsic/hardware/opcua/opcua_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"

namespace fanuc {

// This class provides an OPCUA server mimicking the Fanuc OPCUA server for
// testing purposes. It provides only a subset of the fields of the real OPCUA
// server. Extend as needed for other units tests.
// It contains no real logic. When using it, the unit test need
// to set the values of the fields.
class FanucOpcuaServer {
 public:
  static absl::StatusOr<std::unique_ptr<FanucOpcuaServer>> Create(
      uint16_t port = kOpcuaDefaultPort);
  FanucOpcuaServer(const FanucOpcuaServer&) = delete;
  FanucOpcuaServer& operator=(const FanucOpcuaServer&) = delete;

  intrinsic::opcua::OpcuaServer& OpcuaServer() { return *opcua_server_; }

 private:
  explicit FanucOpcuaServer(uint16_t port = kOpcuaDefaultPort)
      : opcua_server_(std::make_unique<intrinsic::opcua::OpcuaServer>(port)) {}

  std::unique_ptr<intrinsic::opcua::OpcuaServer> opcua_server_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_OPCUA_SERVER_H_
