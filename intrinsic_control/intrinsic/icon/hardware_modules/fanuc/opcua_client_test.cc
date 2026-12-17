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

#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <utility>

#include "absl/base/attributes.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/notification.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "open62541/common.h"
#include "open62541/types.h"

namespace fanuc {

// Test-only access to private members of `FanucOpcuaClient`.
class FanucOpcuaClientTestPeer {
 public:
  // Marks the connection as lost since the system variable mapping was set up,
  // just like the OPC-UA state callback does on a non-good connect status.
  static void SetBadConnectionSinceSystemVariableMapping(
      FanucOpcuaClient& client) {
    client.bad_connection_since_system_variable_mapping_ = true;
  }
  static bool BadConnectionSinceSystemVariableMapping(
      const FanucOpcuaClient& client) {
    return client.bad_connection_since_system_variable_mapping_;
  }
};

namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::testing::AllOf;
using ::testing::HasSubstr;
using ::testing::Not;

// The fake server stops answering requests for `kOpcuaResponseTimeout +
// kServerFreezeMargin`. This must be longer than the response timeout of the
// client, so that the first request on the frozen connection times out. The
// remaining freeze is absorbed by the reconnect (`Disconnect()` sends a
// synchronous CloseSession request, followed by `Connect()`, each with the
// same timeout), so it must stay well below two response timeouts.
constexpr absl::Duration kServerFreezeMargin = absl::Milliseconds(1500);

// Arbitrary but valid payload written in the `SetPayload()` test. The values
// are irrelevant, since the test only checks that the write succeeds.
constexpr double kTestPayloadMassKg = 1.0;
constexpr double kTestPayloadInertiaKgM2 = 0.01;

// Keeps the main loop of `server` blocked for `kOpcuaResponseTimeout +
// kServerFreezeMargin` from construction on. While blocked, the server keeps
// all TCP connections open but does not answer any request, so requests of the
// client time out without the client noticing a closed connection. This mimics
// a half-open TCP connection, e.g. a FANUC OPC-UA server that silently dropped
// the channel.
class ScopedServerFreeze {
 public:
  explicit ScopedServerFreeze(
      FanucOpcuaServer& server ABSL_ATTRIBUTE_LIFETIME_BOUND)
      : thread_([&server, this]() {
          // The server does not iterate while the callback runs.
          CHECK_OK(server.OpcuaServer().CallServerHandle([this](UA_Server*) {
            frozen_.Notify();
            absl::SleepFor(kOpcuaResponseTimeout + kServerFreezeMargin);
            return absl::OkStatus();
          }));
        }) {
    frozen_.WaitForNotification();
  }

 private:
  // Notified once the server's main loop is blocked. Must be declared before
  // `thread_`, since members are initialized in declaration order and the
  // thread uses `frozen_` right away.
  absl::Notification frozen_;
  // Blocks the server's main loop. Joined on destruction, i.e. once the server
  // answers requests again.
  intrinsic::Thread thread_;
};

class FanucOpcuaClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_OK_AND_ASSIGN(server_, FanucOpcuaServer::Create(port_));
    ASSERT_OK_AND_ASSIGN(const auto system_variable_mappings,
                         SystemVariableMappings::CreateForR30iBPlus(
                             /*address_start=*/FanucIndex(1),
                             /*payload_index=*/FanucIndex(1)));
    ASSERT_OK_AND_ASSIGN(
        auto client,
        FanucOpcuaClient::Create(
            "localhost", /*opcua_command_delay=*/absl::ZeroDuration(),
            /*payload_index=*/FanucIndex(1), system_variable_mappings,
            FanucControlBoxVersion::kR30iBPlus, port_));
    client_ = std::make_unique<FanucOpcuaClient>(std::move(client));
  }

  FanucOpcuaServer& server() {
    CHECK(server_ != nullptr);
    return *server_;
  }
  FanucOpcuaClient& client() {
    CHECK(client_ != nullptr);
    return *client_;
  }
  // Shuts down the fake server, so that the client cannot reach it anymore.
  void DestroyServer() { server_.reset(); }
  // Starts a new fake server on `port_` after `DestroyServer()`.
  absl::Status RestartServer() {
    CHECK(server_ == nullptr);
    absl::StatusOr<std::unique_ptr<FanucOpcuaServer>> new_server =
        FanucOpcuaServer::Create(port_);
    if (!new_server.ok()) {
      return std::move(new_server).status();
    }
    server_ = *std::move(new_server);
    return absl::OkStatus();
  }

 private:
  // TCP port on localhost used by the fake OPC-UA server and the client.
  const uint16_t port_ = tsl::net::PickUnusedPortOrDie();
  // Fake FANUC OPC-UA server the client is connected to. Null after
  // `DestroyServer()`.
  std::unique_ptr<FanucOpcuaServer> server_;
  // Client under test. Heap-allocated since `FanucOpcuaClient` is created via
  // a factory and is not move-assignable.
  std::unique_ptr<FanucOpcuaClient> client_;
};

TEST_F(FanucOpcuaClientTest, CanReadFromFakeServer) {
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

// Regression test for b/577918517: if the connection was flagged as lost and
// the connection is half-open, restoring the system variable mapping times out.
// This must lead to a full reconnect instead of returning the error forever.
TEST_F(FanucOpcuaClientTest,
       ReconnectsIfSystemVariableMappingFailsOnHalfOpenConnection) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  FanucOpcuaClientTestPeer::SetBadConnectionSinceSystemVariableMapping(
      client());
  {
    const ScopedServerFreeze freeze(server());
    EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/true), IsOk());
  }
  EXPECT_FALSE(
      FanucOpcuaClientTestPeer::BadConnectionSinceSystemVariableMapping(
          client()));
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

// The explicit reconnect after a failed request must leave the client in a
// state where the system variable mapping is not set up again needlessly.
TEST_F(FanucOpcuaClientTest, ReconnectAfterFailedReadClearsBadConnectionFlag) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  {
    const ScopedServerFreeze freeze(server());
    EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/true), IsOk());
  }
  EXPECT_FALSE(
      FanucOpcuaClientTestPeer::BadConnectionSinceSystemVariableMapping(
          client()));
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

// An explicit reconnect (whose own `Disconnect()` triggers the state callback)
// followed by a half-open connection must not leave the client stuck.
TEST_F(FanucOpcuaClientTest,
       RecoversFromHalfOpenConnectionAfterPreviousReconnect) {
  {
    const ScopedServerFreeze freeze(server());
    ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/true), IsOk());
  }
  {
    const ScopedServerFreeze freeze(server());
    EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/true), IsOk());
  }
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

// `SelectProgram()` is usually the first OPC-UA request after a long motion
// phase (e.g. in `ClearFaults()`), so it must repair a half-open connection
// instead of failing with a write error.
TEST_F(FanucOpcuaClientTest, SelectProgramReconnectsOnHalfOpenConnection) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  {
    const ScopedServerFreeze freeze(server());
    // The fake server never acknowledges the program selection (SNACK), so only
    // the absence of the connection error is checked.
    EXPECT_THAT(client().SelectProgram(/*program_number=*/3),
                Not(StatusIs(absl::StatusCode::kUnavailable)));
  }
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

TEST_F(FanucOpcuaClientTest, StopProgramReconnectsOnHalfOpenConnection) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  {
    const ScopedServerFreeze freeze(server());
    EXPECT_THAT(client().StopProgram(), IsOk());
  }
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

TEST_F(FanucOpcuaClientTest, StartProgramReconnectsOnHalfOpenConnection) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  {
    const ScopedServerFreeze freeze(server());
    // The fake server never reports a running program, so only the absence of
    // the connection error is checked.
    EXPECT_THAT(client().StartProgram(/*program_number=*/3),
                Not(StatusIs(absl::StatusCode::kUnavailable)));
  }
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

TEST_F(FanucOpcuaClientTest, SetPayloadReconnectsOnHalfOpenConnection) {
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
  ASSERT_OK_AND_ASSIGN(const intrinsic::RobotPayload payload,
                       intrinsic::RobotPayload::Create(
                           kTestPayloadMassKg, intrinsic::Pose3d(),
                           intrinsic::eigenmath::Matrix3d::Identity() *
                               kTestPayloadInertiaKgM2));
  {
    const ScopedServerFreeze freeze(server());
    EXPECT_THAT(client().SetPayload(payload), IsOk());
  }
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false), IsOk());
}

TEST_F(FanucOpcuaClientTest,
       SystemVariableMappingErrorIsDistinguishableFromWriteError) {
  FanucOpcuaClientTestPeer::SetBadConnectionSinceSystemVariableMapping(
      client());
  DestroyServer();
  EXPECT_THAT(
      client().GetActiveAlarms(/*reconnect=*/false),
      StatusIs(absl::StatusCode::kFailedPrecondition,
               AllOf(HasSubstr("Failed to set up system variable mapping"),
                     Not(HasSubstr("Failed to write to OPC server")))));
}

// Once the client knows it is disconnected and the system variable mapping must
// be restored, `RestoreSystemVariableMappingIfNeeded()` must skip attempting
// the mapping on the dead connection: without `reconnect` it returns
// `UnavailableError` directly, and with `reconnect` it reconnects directly.
TEST_F(FanucOpcuaClientTest,
       DisconnectedClientSkipsMappingAttemptUntilReconnect) {
  FanucOpcuaClientTestPeer::SetBadConnectionSinceSystemVariableMapping(
      client());
  DestroyServer();
  // First call still believes the connection is open, so it attempts to restore
  // the mapping, fails, and transitions the client to disconnected while
  // keeping `bad_connection_since_system_variable_mapping_` set.
  ASSERT_THAT(client().GetActiveAlarms(/*reconnect=*/false),
              StatusIs(absl::StatusCode::kFailedPrecondition));
  ASSERT_FALSE(client().IsConnected());
  ASSERT_TRUE(FanucOpcuaClientTestPeer::BadConnectionSinceSystemVariableMapping(
      client()));

  // Now that the client knows it is disconnected, a non-reconnecting call fails
  // immediately without attempting to set up the system variable mapping.
  EXPECT_THAT(
      client().GetActiveAlarms(/*reconnect=*/false),
      StatusIs(
          absl::StatusCode::kUnavailable,
          AllOf(HasSubstr("Disconnected from OPC server"),
                Not(HasSubstr("Failed to set up system variable mapping")))));

  // Once the server is reachable again, a reconnecting call reconnects directly
  // and restores the system variable mapping.
  ASSERT_THAT(RestartServer(), IsOk());
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/true), IsOk());
  EXPECT_TRUE(client().IsConnected());
  EXPECT_FALSE(
      FanucOpcuaClientTestPeer::BadConnectionSinceSystemVariableMapping(
          client()));
}

TEST_F(FanucOpcuaClientTest, ReadErrorIncludesOpcuaStatusCode) {
  DestroyServer();
  EXPECT_THAT(client().GetActiveAlarms(/*reconnect=*/false),
              StatusIs(absl::StatusCode::kUnavailable,
                       AllOf(HasSubstr("Failed to read from OPC server: "),
                             HasSubstr(UA_StatusCode_name(
                                 UA_STATUSCODE_BADSECURECHANNELCLOSED)))));
}

TEST_F(FanucOpcuaClientTest, WriteErrorIncludesOpcuaStatusCode) {
  DestroyServer();
  EXPECT_THAT(client().ClearFaults(),
              StatusIs(absl::StatusCode::kUnavailable,
                       AllOf(HasSubstr("Failed to write to OPC server: "),
                             HasSubstr(UA_StatusCode_name(
                                 UA_STATUSCODE_BADSECURECHANNELCLOSED)))));
}

}  // namespace
}  // namespace fanuc
