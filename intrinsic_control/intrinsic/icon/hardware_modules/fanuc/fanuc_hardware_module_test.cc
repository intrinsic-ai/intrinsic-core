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

#include "intrinsic/icon/hardware_modules/fanuc/fanuc_hardware_module.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "grpcpp/server_builder.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/hardware/opcua/opcua_client.h"
#include "intrinsic/hardware/opcua/opcua_write_request.h"
#include "intrinsic/icon/control/mock_realtime_clock.h"
#include "intrinsic/icon/hal/default_hardware_interfaces.h"  // IWYU pragma: keep
#include "intrinsic/icon/hal/hardware_interface_handle.h"
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/hardware_module_init_context.h"
#include "intrinsic/icon/hal/icon_state_register.h"
#include "intrinsic/icon/hal/interfaces/force_sensor.fbs.h"
#include "intrinsic/icon/hal/interfaces/force_torque.fbs.h"
#include "intrinsic/icon/hal/interfaces/icon_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/robot_payload_utils.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_inspection.pb.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fake_stream_motion_server_factory.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_ftp_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_stream_motion_server.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_opcua_server.h"
#include "intrinsic/icon/interprocess/binary_futex.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/proto/safety_status.pb.h"
#include "intrinsic/icon/testing/fake_lockstep_clock.h"
#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/current_cycle.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto/matrix.pb.h"
#include "intrinsic/math/proto/point.pb.h"
#include "intrinsic/math/proto/pose.pb.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "open62541/types.h"

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;

namespace fanuc {

namespace {

constexpr uint32_t kStatusReadyToReceiveCommand = 0b101;
constexpr uint32_t kAllOffStatus = 0;
constexpr uint32_t kReadyStatus = 1 << 2;

constexpr float kMaxPayload = 10.0f;
// Tolerance on RobotPayload::IsApprox across OPC-UA float32 round-trips.
constexpr double kPayloadReadbackTolerance = 1e-4;

TEST(FanucHardwareModuleTest, ErrorOnNotReady) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kAllOffStatus);
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("not ready")));
}

TEST(FanucHardwareModuleTest, ErrorOnNotReadyToReceiveCommand) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kReadyStatus);
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("not ready to receive commands")));
}

TEST(FanucHardwareModuleTest, NoErrorOnValidAndReady) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_OK(FanucHardwareModule::InspectPacket(
      packet, previous_packet,
      /*motion_enabled=*/true,
      /*cycle_duration=*/absl::Milliseconds(4)));
}

TEST(FanucHardwareModuleTest, ErrorOnContactStop) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(1);  // IsError = true
  packet.contact_stop_status = stream_motion::ContactStopStatus::kStop;
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("contact stop")));
}

TEST(FanucHardwareModuleTest, ErrorOnContactEscape) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(1);  // IsError = true
  packet.contact_stop_status = stream_motion::ContactStopStatus::kEscape;
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("contact escape")));
}

TEST(FanucHardwareModuleTest, ErrorOnEmergencyStoppedAndRobotError) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(
      5);  // IsError = true, IsEmergencyStopped = true
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("emergency stop")));
}

TEST(FanucHardwareModuleTest, ErrorOnGenericRobotError) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(1);  // IsError = true
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("robot error")));
}

TEST(FanucHardwareModuleTest, NoErrorOnTeachPendantEnabledWithoutRobotError) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(
      2);  // IsError = false, IsTeachPendantEnabled = true
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_OK(FanucHardwareModule::InspectPacket(
      packet, previous_packet,
      /*motion_enabled=*/true,
      /*cycle_duration=*/absl::Milliseconds(4)));
}

TEST(FanucHardwareModuleTest, ErrorOnContactStopWithoutRobotError) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(0);  // IsError = false
  packet.contact_stop_status = stream_motion::ContactStopStatus::kStop;
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_THAT(FanucHardwareModule::InspectPacket(
                  packet, previous_packet,
                  /*motion_enabled=*/true,
                  /*cycle_duration=*/absl::Milliseconds(4)),
              StatusIs(absl::StatusCode::kFailedPrecondition,
                       testing::HasSubstr("contact stop")));
}

TEST(FanucHardwareModuleTest, NoErrorOnContactStopWhenMotionDisabled) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.robot_status = stream_motion::RobotStatus(1);  // IsError = true
  packet.contact_stop_status = stream_motion::ContactStopStatus::kStop;
  intrinsic::InvalidUntilSet<stream_motion::GeneralizedStatus> previous_packet;
  EXPECT_OK(FanucHardwareModule::InspectPacket(
      packet, previous_packet,
      /*motion_enabled=*/false,
      /*cycle_duration=*/absl::Milliseconds(4)));
}

absl::Status SetMaxPayload(FanucOpcuaClient& opcua_client, float max_payload) {
  INTR_ASSIGN_OR_RETURN(const auto mapping,
                        opcua_client.GetSystemVariableMappings()->GetMapping(
                            kMaxPayloadMappingName));

  const int32_t max_payload_int = std::bit_cast<int32_t>(max_payload);
  PartialHoldingRegisters partial_holding_registers = {
      .values = {static_cast<int16_t>(max_payload_int),
                 static_cast<int16_t>(max_payload_int >> 16)},
      .offset = ToOpcuaIndex(mapping.address),
  };
  return opcua_client.WritePartialHoldingRegisters(partial_holding_registers);
}

absl::Status SetActivePayloadIndex(FanucOpcuaClient& opcua_client,
                                   int16_t index) {
  INTR_ASSIGN_OR_RETURN(const auto mapping,
                        opcua_client.GetSystemVariableMappings()->GetMapping(
                            kCurrentPayloadIndexMappingName));

  PartialHoldingRegisters partial_holding_registers = {
      .values = {index},
      .offset = ToOpcuaIndex(mapping.address),
  };
  return opcua_client.WritePartialHoldingRegisters(partial_holding_registers);
}

// Retries picking an unused port and creating a server to guard against TOCTOU
// port races between PickUnusedPortOrDie() and bind().
template <typename CreateFn>
auto CreateServerWithUnusedPort(int& port, CreateFn&& create_fn) {
  constexpr int kMaxPortAttempts = 10;
  for (int attempt = 1;; ++attempt) {
    port = tsl::net::PickUnusedPortOrDie();
    auto server_or = create_fn(port);
    if (server_or.ok() || attempt >= kMaxPortAttempts) {
      return server_or;
    }
    LOG(WARNING) << "Failed to bind port " << port << " (attempt " << attempt
                 << "/" << kMaxPortAttempts << "): " << server_or.status();
  }
}

class FanucHardwareModuleTestFixture
    : public ::testing::TestWithParam<
          intrinsic_proto::icon::FanucConfig::StreamMotionProtocol> {
 public:
  void SetUp() override {
    auto safe_cast = [](int value) -> uint16_t {
      CHECK_GE(value, 0);
      CHECK_LE(value, 65535);
      return static_cast<uint16_t>(value);
    };

    const std::string host_ip = "127.0.0.1";
    const auto stream_motion_protocol = GetParam();
    ASSERT_OK_AND_ASSIGN(
        stream_motion_server_,
        CreateServerWithUnusedPort(stream_motion_port_, [&](int port) {
          return FakeStreamMotionServerFactory::Create(
              {.host_ip = host_ip,
               .port = safe_cast(port),
               .control_frequency_hz = control_frequency_hz_},
              stream_motion_protocol);
        }));
    ASSERT_OK(stream_motion_server_->Start());

    ASSERT_OK_AND_ASSIGN(opcua_server_,
                         CreateServerWithUnusedPort(opcua_port_, [&](int port) {
                           return FanucOpcuaServer::Create(safe_cast(port));
                         }));

    ftp_server_ = std::make_unique<FakeFtpServer>(host_ip, /*port=*/0, "", "",
                                                  "ftp_connection");
    ASSERT_OK(ftp_server_->Start());
    ftp_port_ = ftp_server_->GetPort();

    constexpr FanucIndex payload_index(1);
    ASSERT_OK_AND_ASSIGN(system_variable_mappings_,
                         SystemVariableMappings::CreateForR30iBPlus(
                             /*address_start=*/FanucIndex(1), payload_index));
    const auto config_values = FanucR30iBPlusConfigurationValues(
        /*robot_model=*/"", /*filter_length=*/1);
    ASSERT_OK(FanucVerificationAndSetupManager::EnrichSystemVariableMappings(
        *system_variable_mappings_, config_values));
    ASSERT_OK_AND_ASSIGN(FanucOpcuaClient opcua_client,
                         FanucOpcuaClient::Create(
                             "localhost", absl::Seconds(0.1), FanucIndex(1),
                             *system_variable_mappings_,
                             FanucControlBoxVersion::kR30iBPlus, opcua_port_));
    opcua_client_ = std::make_unique<FanucOpcuaClient>(std::move(opcua_client));

    hardware_module_ = std::make_unique<FanucHardwareModule>(
        FanucHardwareModule::Configuration{
            .ftp_port = safe_cast(ftp_port_),
            .opcua_port = safe_cast(opcua_port_),
            .stream_motion_port = safe_cast(stream_motion_port_),
            // Phase alignment only works on a RT system, which our test workers
            // are not.
            .wait_for_phase_alignment = false});

    shared_memory_namespace_ = intrinsic::icon::UniqueMemoryNamespace();
    intrinsic_proto::icon::FanucConfig fanuc_config;
    fanuc_config.set_controller_ip(host_ip);
    fanuc_config.set_stream_motion_protocol(stream_motion_protocol);
    fanuc_config.mutable_automated_setup()->set_mode(
        intrinsic_proto::icon::FanucConfig::VerificationAndSetupConfig::
            VERIFY_AND_LOG);
    // Target clock ticks halfway between incoming status packets to maximize
    // jitter margin on non-realtime test workers.
    ASSERT_OK(intrinsic::FromAbslDuration(
        absl::Seconds(0.5 / control_frequency_hz_),
        fanuc_config.mutable_desired_cycle_phase_shift()));
    ConfigureFanucConfig(fanuc_config);

    intrinsic_proto::icon::HardwareModuleConfig config;
    config.set_control_frequency_hz(control_frequency_hz_);
    ASSERT_TRUE(config.mutable_module_config()->PackFrom(fanuc_config));
    constexpr absl::string_view kModuleName = "the_fancy_fanuc";
    config.set_name(kModuleName);
    intrinsic::icon::ModuleConfig module_config(
        config, shared_memory_namespace_, &mock_realtime_clock_);

    // Drive the test lockstep thread from the hardware module's synchronized
    // clock ticks instead of an independent sleep loop.
    ON_CALL(mock_realtime_clock_,
            TickBlockingWithDeadline(testing::_, testing::_))
        .WillByDefault([this](intrinsic::Time, absl::Time) {
          return clock_tick_futex_.Post();
        });
    ON_CALL(mock_realtime_clock_, Reset(testing::_))
        .WillByDefault(testing::Return(intrinsic::icon::OkStatus()));

    ASSERT_OK_AND_ASSIGN(shm_manager_,
                         intrinsic::icon::SharedMemoryManager::Create(
                             shared_memory_namespace_, kModuleName));
    auto interface_registry =
        intrinsic::icon::HardwareInterfaceRegistry(*shm_manager_);
    ASSERT_OK_AND_ASSIGN(
        icon_state_interface_,
        interface_registry.AdvertiseMutableInterface<intrinsic_fbs::IconState>(
            intrinsic::icon::kIconStateInterfaceName));
    grpc::ServerBuilder builder;
    intrinsic::icon::HardwareModuleInitContext init_context(
        interface_registry, builder, module_config);

    ASSERT_OK(SetMaxPayload(*opcua_client_, kMaxPayload));
    ASSERT_OK(SetActivePayloadIndex(*opcua_client_, 1));

    BeforeInit(*hardware_module_);
    ASSERT_OK(hardware_module_->Init(init_context));

    raw_opcua_client_ = std::make_unique<intrinsic::opcua::OpcuaClient>(
        absl::StrCat("opc.tcp://", host_ip, ":", opcua_port_,
                     kFanucUaServerPath),
        intrinsic::opcua::OpcuaClient::Authentication(),
        /*timeout=*/absl::Seconds(5));
    ASSERT_OK(raw_opcua_client_->Connect());
    ASSERT_OK(raw_opcua_client_->KeepConnectionHealthyOrReconnect());

    // There is no connection between OPC UA and Stream Motion server, so we
    // need to start the fake Stream Motion program so that EnableMotion can
    // succeed.
    stream_motion_server_->StartStreamMotion();
  }

  void TearDown() override {
    if (stream_motion_server_) {
      ASSERT_OK(stream_motion_server_->Stop());
    }
  }

  // Enables motion and ticks the hardware module until `timeout`. Returns a
  // thread object, in which it reads the status and applies the command. The
  // `lock_step_mutex` is used to synchronize the main thread and the
  // motion commands or read status interfaces. The function starts the Stream
  // Motion server and waits until the first command is sent to the fake Stream
  // Motion server. `lock_step_mutex` must outlive the returned thread.
  // motion server. `lock_step_mutex` must outlive the returned thread.
  absl::StatusOr<intrinsic::Thread> EnableMotionAndTick(
      absl::Mutex& lock_step_mutex,
      absl::Duration timeout = absl::Seconds(10)) {
    const auto deadline = absl::Now() + timeout;

    auto motion_enabled = std::make_shared<bool>(false);
    auto apply_command_called =
        std::make_shared<intrinsic::icon::BinaryFutex>();
    intrinsic::Thread lock_step_thread([this, &lock_step_mutex, deadline,
                                        motion_enabled, apply_command_called](
                                           intrinsic::StopToken stop) {
      intrinsic::icon::HardwareInterfaceRegistry interface_registry(
          *shm_manager_);
      ASSERT_OK_AND_ASSIGN(
          auto joint_position_command,
          interface_registry
              .GetMutableInterfaceHandle<intrinsic_fbs::JointPositionCommand>(
                  "joint_position_command"));

      ASSERT_OK_AND_ASSIGN(
          auto icon_state,
          interface_registry
              .GetMutableInterfaceHandle<intrinsic_fbs::IconState>(
                  intrinsic::icon::kIconStateInterfaceName));
      size_t current_cycle = 0;
      const absl::Duration tick_wait_timeout =
          absl::Seconds(1.0 / control_frequency_hz_);
      while (!stop.stop_requested() && absl::Now() < deadline) {
        const intrinsic::icon::RealtimeStatus tick_status =
            clock_tick_futex_.WaitFor(tick_wait_timeout);
        // Re-check `stop` and `deadline` on timeout; non-realtime jitter and
        // initial phase alignment can also exceed one nominal cycle.
        if (tick_status.code() == absl::StatusCode::kDeadlineExceeded) {
          continue;
        }
        ASSERT_OK(tick_status);
        absl::MutexLock lock(&lock_step_mutex);
        intrinsic::icon::Cycle::SetCurrentCycle(++current_cycle);
        EXPECT_OK(hardware_module_->ReadStatus());
        if (*motion_enabled) {
          const auto now = intrinsic::Clock::now();
          icon_state->mutate_current_cycle(current_cycle);
          icon_state.UpdatedAt(now);
          joint_position_command.UpdatedAt(now);
          EXPECT_OK(hardware_module_->ApplyCommand());
          if (const auto status = apply_command_called->Post(); !status.ok()) {
            LOG_EVERY_N_SEC(ERROR, 10)
                << "Failed to post apply command called: " << status;
          }
        }
      }
      LOG(INFO) << "Lockstep thread ended.";
    });

    INTR_RETURN_IF_ERROR(hardware_module_->EnableMotion());
    {
      absl::MutexLock lock(&lock_step_mutex);
      LOG(INFO) << "Setting motion enabled to true in test fixture";
      *motion_enabled = true;
      INTR_RETURN_IF_ERROR(hardware_module_->Enabled());
    }
    INTR_RET_CHECK_OK(apply_command_called->WaitUntil(deadline));
    return std::move(lock_step_thread);
  }

 protected:
  // Lets derived fixtures adjust the module config before Init().
  virtual void ConfigureFanucConfig(intrinsic_proto::icon::FanucConfig&) {}
  virtual void BeforeInit(FanucHardwareModule& hardware_module) {}

  double control_frequency_hz_ = 50.0;
  // Signaled by `mock_realtime_clock_` on each `TickClock()` call; declared
  // before `hardware_module_` so it outlives `ControlLoopSynchronizer`'s clock
  // thread during teardown.
  intrinsic::icon::BinaryFutex clock_tick_futex_{/*posted=*/false,
                                                 /*private_futex=*/true};
  testing::NiceMock<intrinsic::icon::MockRealtimeClock> mock_realtime_clock_;
  std::unique_ptr<FakeFtpServer> ftp_server_;
  std::unique_ptr<FakeStreamMotionServer> stream_motion_server_;
  std::unique_ptr<FanucOpcuaServer> opcua_server_;
  std::unique_ptr<FanucOpcuaClient> opcua_client_;
  std::unique_ptr<intrinsic::icon::SharedMemoryManager> shm_manager_;
  std::unique_ptr<FanucHardwareModule> hardware_module_;
  std::string shared_memory_namespace_;
  int opcua_port_;
  int stream_motion_port_;
  int ftp_port_;
  intrinsic::InvalidUntilSet<SystemVariableMappings> system_variable_mappings_;
  intrinsic::icon::MutableHardwareInterfaceHandle<intrinsic_fbs::IconState>
      icon_state_interface_;
  std::unique_ptr<intrinsic::opcua::OpcuaClient> raw_opcua_client_;
};

TEST_P(FanucHardwareModuleTestFixture, FixtureWorks) {}

TEST_P(FanucHardwareModuleTestFixture, HWMActivationAndDeactivationWorks) {
  EXPECT_OK(hardware_module_->Prepare());
  EXPECT_OK(hardware_module_->Activate());
  EXPECT_OK(hardware_module_->Deactivate());
  EXPECT_OK(hardware_module_->Shutdown());
}

TEST_P(FanucHardwareModuleTestFixture, HWMEnableMotionWorks) {
  EXPECT_OK(hardware_module_->Prepare());
  EXPECT_OK(hardware_module_->Activate());

  absl::Mutex lock_step_mutex;
  ASSERT_OK_AND_ASSIGN(intrinsic::Thread lock_step_thread,
                       EnableMotionAndTick(lock_step_mutex));
}

TEST_P(FanucHardwareModuleTestFixture, SetPayloadDuringEnabling) {
  intrinsic::Pose3d cog;
  cog.translation() = intrinsic::eigenmath::Vector3d(0.002, 0.003, 0.004);
  ASSERT_OK_AND_ASSIGN(
      const auto commanded_payload,
      intrinsic::RobotPayload::Create(
          6.8f, cog,
          intrinsic::eigenmath::Vector3d(0.1, 0.1, 0.1).asDiagonal()));

  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      auto payload_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::PayloadCommand>(
              "payload_command"));

  ASSERT_OK_AND_ASSIGN(
      const auto payload_state,
      interface_registry.GetMutableInterfaceHandle<intrinsic_fbs::PayloadState>(
          "payload_state"));

  ASSERT_OK(intrinsic_fbs::CopyTo(commanded_payload,
                                  *payload_command->mutable_full_payload()));

  EXPECT_OK(hardware_module_->Prepare());
  EXPECT_OK(hardware_module_->Activate());

  absl::Mutex lock_step_mutex;
  // Enabling will set the payload and check that it was correctly applied on
  // the fake FANUC opcua server.
  ASSERT_OK_AND_ASSIGN(intrinsic::Thread lock_step_thread,
                       EnableMotionAndTick(lock_step_mutex));
  {
    absl::MutexLock lock(&lock_step_mutex);
    std::optional<intrinsic::RobotPayloadBase> received_payload;
    ASSERT_OK(intrinsic::icon::CopyTo(*payload_state->full_payload(),
                                      received_payload));
    EXPECT_EQ(received_payload, commanded_payload);
  }

  // Stop ticking the hardware module before deactivating it.
  lock_step_thread.request_stop();
  lock_step_thread.join();

  EXPECT_OK(hardware_module_->Deactivate());
  EXPECT_OK(hardware_module_->Shutdown());
}

TEST_P(FanucHardwareModuleTestFixture,
       RejectsOverMaxPayloadWithoutMutatingController) {
  intrinsic::Pose3d initial_cog;
  initial_cog.translation() = intrinsic::eigenmath::Vector3d(0.01, 0.02, 0.03);
  ASSERT_OK_AND_ASSIGN(
      const intrinsic::RobotPayload initial_payload,
      intrinsic::RobotPayload::Create(
          2.5, initial_cog,
          Eigen::DiagonalMatrix<double, 3>(0.04, 0.05, 0.06).toDenseMatrix()));
  ASSERT_OK(opcua_client_->SetPayload(initial_payload));

  // 12.0 kg exceeds kMaxPayload (10.0 kg) while still being below 2x max;
  // EnableMotion must reject it before writing to the controller or updating
  // payload_state.
  ASSERT_OK_AND_ASSIGN(
      const intrinsic::RobotPayload over_max_payload,
      intrinsic::RobotPayload::Create(12.0, intrinsic::Pose3d::Identity(),
                                      intrinsic::eigenmath::Matrix3d::Zero()));

  const intrinsic::icon::HardwareInterfaceRegistry interface_registry(
      *shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      intrinsic::icon::MutableHardwareInterfaceHandle<
          intrinsic_fbs::PayloadCommand>
          payload_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::PayloadCommand>(
              "payload_command"));
  ASSERT_OK_AND_ASSIGN(
      const auto payload_state,
      interface_registry.GetMutableInterfaceHandle<intrinsic_fbs::PayloadState>(
          "payload_state"));
  ASSERT_OK(intrinsic_fbs::CopyTo(over_max_payload,
                                  *payload_command->mutable_full_payload()));

  ASSERT_OK(hardware_module_->Prepare());
  ASSERT_OK(hardware_module_->Activate());
  EXPECT_THAT(hardware_module_->EnableMotion(),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       testing::HasSubstr("exceeds robot maximum payload")));

  ASSERT_OK_AND_ASSIGN(const intrinsic::RobotPayload controller_payload,
                       opcua_client_->GetPayload());
  EXPECT_TRUE(
      controller_payload.IsApprox(initial_payload, kPayloadReadbackTolerance));
  std::optional<intrinsic::RobotPayloadBase> published_payload;
  ASSERT_OK(intrinsic::icon::CopyTo(*payload_state->full_payload(),
                                    published_payload));
  EXPECT_EQ(published_payload, std::nullopt);

  EXPECT_OK(hardware_module_->Deactivate());
  EXPECT_OK(hardware_module_->Shutdown());
}

TEST_P(FanucHardwareModuleTestFixture, PositionIsCommandedAndReceived) {
  const auto deadline = absl::Now() + absl::Seconds(10);
  EXPECT_OK(hardware_module_->Prepare());
  EXPECT_OK(hardware_module_->Activate());

  absl::Mutex lock_step_mutex;
  ASSERT_OK_AND_ASSIGN(intrinsic::Thread lock_step_thread,
                       EnableMotionAndTick(lock_step_mutex));

  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      auto joint_position_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::JointPositionCommand>(
              "joint_position_command"));
  ASSERT_OK_AND_ASSIGN(
      const auto joint_position_state,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::JointPositionState>(
              "joint_position_state"));
  const auto delta_t =
      1.0 / stream_motion_server_->GetConfig().control_frequency_hz;
  std::vector<double> commanded_joint_positions(
      stream_motion_server_->GetConfig().num_dof, 0.0);
  for (int i = 0; i < stream_motion_server_->GetConfig().num_dof; ++i) {
    const double pos = joint_position_state->position()->Get(i);

    const double new_pos = pos + (1.0 / 6.0) *
                                     stream_motion_server_->GetConfig()
                                         .limits.zero_payload_limits[0]
                                         .max_jerk[i] *
                                     std::pow(delta_t, 3);
    commanded_joint_positions[i] = new_pos;
  }
  {
    // Now we can set the commanded positions which is taken up by the
    // hardware module in the lock_step_thread.
    absl::MutexLock lock(&lock_step_mutex);
    for (int i = 0; i < stream_motion_server_->GetConfig().num_dof; ++i) {
      joint_position_command->mutable_position()->Mutate(
          i, commanded_joint_positions[i]);
    }
  }
  const double kPrecision = 1e-6;
  // Wait until the commanded positions are reached.
  {
    while (true) {
      absl::SleepFor(absl::Seconds(delta_t));
      bool all_commanded_positions_reached = true;
      {
        absl::MutexLock lock(&lock_step_mutex);
        for (int i = 0; i < stream_motion_server_->GetConfig().num_dof; ++i) {
          const double pos = joint_position_state->position()->Get(i);
          if (std::abs(pos - commanded_joint_positions[i]) > kPrecision) {
            all_commanded_positions_reached = false;
            break;
          }
        }
      }
      if (all_commanded_positions_reached) {
        break;
      }
      if (absl::Now() > deadline) {
        ADD_FAILURE()
            << "Timed out waiting for commanded positions to be reached";
        break;
      }
    }
    // Also check what the fake stream motion server reports as the joint
    // positions.
    EXPECT_THAT(stream_motion_server_->GetFlowstateJointPositions(),
                testing::Pointwise(testing::DoubleNear(kPrecision),
                                   commanded_joint_positions));
  }

  // Stop ticking the hardware module before deactivating it.
  lock_step_thread.request_stop();
  lock_step_thread.join();

  EXPECT_OK(hardware_module_->Deactivate());
  EXPECT_OK(hardware_module_->Shutdown());
}

TEST_P(FanucHardwareModuleTestFixture, InspectionDataIsPublished) {
  intrinsic::Pose3d cog;
  cog.translation() = intrinsic::eigenmath::Vector3d(0.002, 0.003, 0.004);
  ASSERT_OK_AND_ASSIGN(
      auto given_payload,
      intrinsic::RobotPayload::Create(
          6.8f, cog,
          intrinsic::eigenmath::Vector3d(0.1, 0.1, 0.1).asDiagonal()));

  // Set the data first via the opcua client.
  {
    ASSERT_OK(opcua_client_->SetPayload(given_payload));
    EXPECT_THAT(opcua_client_->GetMaxPayloadMass(), IsOkAndHolds(kMaxPayload));

    intrinsic::opcua::WriteRequest write_request_mode_state(kModeStateNodeId);
    EXPECT_TRUE(write_request_mode_state.SetScalarValue(0, "T1"));
    EXPECT_TRUE(
        raw_opcua_client_
            ->Write(
                write_request_mode_state,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult == UA_STATUSCODE_GOOD);

    intrinsic::opcua::WriteRequest write_request_alarm(kAlarmNodeId);
    EXPECT_TRUE(write_request_alarm.SetArrayValue(
        0, std::vector<const char*>{"Test Alarm", "Real Alarm", "duh!"}));
    EXPECT_TRUE(
        raw_opcua_client_
            ->Write(
                write_request_alarm,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult == UA_STATUSCODE_GOOD);

    intrinsic::opcua::WriteRequest write_request_op_state(
        kOperationStateNodeId);
    EXPECT_TRUE(write_request_op_state.SetScalarValue(
        0, static_cast<uint16_t>(OperationState::ESTOP)));
    EXPECT_TRUE(
        raw_opcua_client_
            ->Write(
                write_request_op_state,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult == UA_STATUSCODE_GOOD);

    // Wait for the monitoring thread to pick up the changes.
    const absl::Time deadline = absl::Now() + absl::Seconds(5);
    bool inspection_data_updated = false;
    while (absl::Now() < deadline) {
      intrinsic_proto::icon::v1::HardwareModuleInspectionData data;
      if (hardware_module_->ProvideInspectionData(data).ok() &&
          data.active_alarms().events_size() == 3) {
        inspection_data_updated = true;
        break;
      }
      absl::SleepFor(absl::Milliseconds(10));
    }
    EXPECT_TRUE(inspection_data_updated);
  }

  // Now check that the inspection data is correct.
  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData data;
    EXPECT_OK(hardware_module_->ProvideInspectionData(data));

    ASSERT_TRUE(data.has_hardware_specific_data());
    intrinsic_proto::icon::FanucInspectionData fanuc_inspection;
    ASSERT_TRUE(data.hardware_specific_data().UnpackTo(&fanuc_inspection));
    EXPECT_THAT(
        data.active_alarms().events(),
        testing::UnorderedElementsAre(
            testing::Property(&intrinsic_proto::icon::v1::Event::message,
                              "Test Alarm"),
            testing::Property(&intrinsic_proto::icon::v1::Event::message,
                              "Real Alarm"),
            testing::Property(&intrinsic_proto::icon::v1::Event::message,
                              "duh!")));
    EXPECT_NEAR(fanuc_inspection.max_payload(), kMaxPayload, 1e-6);
    ASSERT_TRUE(fanuc_inspection.has_payload());
    EXPECT_NEAR(fanuc_inspection.payload().mass_kg(), given_payload.mass(),
                1e-6);

    ASSERT_OK_AND_ASSIGN(const intrinsic::RobotPayload payload,
                         intrinsic::FromProto(fanuc_inspection.payload()));
    EXPECT_TRUE(payload.IsApprox(given_payload, 1e-3));
    ASSERT_TRUE(data.has_safety_status());
    EXPECT_EQ(data.safety_status().mode_of_safe_operation(),
              intrinsic_proto::icon::MODE_OF_SAFE_OPERATION_TEACHING_1);
    EXPECT_EQ(data.safety_status().estop_button_status(),
              intrinsic_proto::icon::BUTTON_STATUS_ENGAGED);
    EXPECT_TRUE(fanuc_inspection.opcua_connected());
    // We have not enabled motion yet, so the robot is not ready to receive
    // commands and the stream motion is not active.
    EXPECT_FALSE(fanuc_inspection.robot_ready_to_receive_commands());
    EXPECT_FALSE(fanuc_inspection.stream_motion_active());
    EXPECT_FALSE(fanuc_inspection.embedded_force_torque_active());
    EXPECT_EQ(fanuc_inspection.force_sensor_type(), 0u);
  }
}

TEST(FanucHardwareModuleTest, ForceTorqueProcessorPassesThroughAndTares) {
  FanucHardwareModule::ForceTorqueProcessor processor;

  // Before tare, wrench passes through un-negated (ICON negates once).
  const auto initial =
      processor.ProcessReading({1.5f, -2.5f, 3.5f}, {0.1f, -0.2f, 0.3f});
  EXPECT_FALSE(processor.taring_in_progress);
  EXPECT_NEAR(initial[0], 1.5, 1e-6);
  EXPECT_NEAR(initial[1], -2.5, 1e-6);
  EXPECT_NEAR(initial[2], 3.5, 1e-6);
  EXPECT_NEAR(initial[3], 0.1, 1e-6);
  EXPECT_NEAR(initial[4], -0.2, 1e-6);
  EXPECT_NEAR(initial[5], 0.3, 1e-6);

  // Start a 3-cycle software tare averaging window.
  processor.StartTare(3);
  EXPECT_TRUE(processor.taring_in_progress);

  (void)processor.ProcessReading({10.0f, -4.0f, 6.0f}, {1.0f, -2.0f, 3.0f});
  EXPECT_TRUE(processor.taring_in_progress);
  (void)processor.ProcessReading({12.0f, -6.0f, 9.0f}, {2.0f, -4.0f, 6.0f});
  EXPECT_TRUE(processor.taring_in_progress);
  const auto on_complete =
      processor.ProcessReading({14.0f, -8.0f, 12.0f}, {3.0f, -6.0f, 9.0f});
  EXPECT_FALSE(processor.taring_in_progress);

  // Average offset = [12, -6, 9, 2, -4, 6]; last sample minus offset =
  // [2, -2, 3, 1, -2, 3].
  EXPECT_NEAR(on_complete[0], 2.0, 1e-6);
  EXPECT_NEAR(on_complete[1], -2.0, 1e-6);
  EXPECT_NEAR(on_complete[2], 3.0, 1e-6);
  EXPECT_NEAR(on_complete[3], 1.0, 1e-6);
  EXPECT_NEAR(on_complete[4], -2.0, 1e-6);
  EXPECT_NEAR(on_complete[5], 3.0, 1e-6);

  // Steady reading equal to the tare offset zeros cleanly.
  const auto zeroed =
      processor.ProcessReading({12.0f, -6.0f, 9.0f}, {2.0f, -4.0f, 6.0f});
  for (int i = 0; i < 6; ++i) {
    EXPECT_NEAR(zeroed[i], 0.0, 1e-6);
  }
}

TEST(FanucHardwareModuleTest, ForceTorqueProcessorButterworthLowpass) {
  FanucHardwareModule::ForceTorqueProcessor processor;
  constexpr double kSampleRateHz = 500.0;
  constexpr double kCutoffHz = 10.0;
  constexpr double kPi = 3.14159265358979323846;
  processor.ConfigureLowpass(kCutoffHz, kSampleRateHz);
  EXPECT_TRUE(processor.lpf_enabled);

  // Constant input initializes bump-free with exact unity DC gain.
  for (int n = 0; n < 20; ++n) {
    const auto out =
        processor.ProcessReading({10.0f, -5.0f, 20.0f}, {1.0f, -2.0f, 0.5f});
    EXPECT_NEAR(out[0], 10.0, 1e-9);
    EXPECT_NEAR(out[1], -5.0, 1e-9);
    EXPECT_NEAR(out[2], 20.0, 1e-9);
    EXPECT_NEAR(out[3], 1.0, 1e-9);
    EXPECT_NEAR(out[4], -2.0, 1e-9);
    EXPECT_NEAR(out[5], 0.5, 1e-9);
  }

  // Completing tare snaps the biquad state bump-free to zero (no ringing).
  processor.StartTare(5);
  for (int n = 0; n < 5; ++n) {
    (void)processor.ProcessReading({10.0f, -5.0f, 20.0f}, {1.0f, -2.0f, 0.5f});
  }
  EXPECT_FALSE(processor.taring_in_progress);
  for (int n = 0; n < 20; ++n) {
    const auto out =
        processor.ProcessReading({10.0f, -5.0f, 20.0f}, {1.0f, -2.0f, 0.5f});
    for (int i = 0; i < 6; ++i) {
      EXPECT_NEAR(out[i], 0.0, 1e-9);
    }
  }

  // A 63.5 Hz structural resonance sinusoid is attenuated by more than 30 dB.
  processor.ResetFilter();
  double max_steady_63hz = 0.0;
  for (int n = 0; n < 400; ++n) {
    const float fz = static_cast<float>(
        20.0 + 10.0 * std::sin(2.0 * kPi * 63.5 * n / kSampleRateHz));
    const auto out =
        processor.ProcessReading({10.0f, -5.0f, fz}, {1.0f, -2.0f, 0.5f});
    if (n >= 200) {
      max_steady_63hz = std::max(max_steady_63hz, std::abs(out[2]));
    }
  }
  // Input amplitude = 10 N; -32.1 dB corresponds to ~0.25 N (< 0.35 N).
  EXPECT_LT(max_steady_63hz, 0.35);

  // A 250 Hz alternating step (Nyquist at 500 Hz) is attenuated by > 50 dB.
  processor.ResetFilter();
  double max_steady_250hz = 0.0;
  for (int n = 0; n < 400; ++n) {
    const float fx = (n % 2 == 0) ? 20.0f : 0.0f;  // 10 +/- 10 N around tare 10
    const auto out =
        processor.ProcessReading({fx, -5.0f, 20.0f}, {1.0f, -2.0f, 0.5f});
    if (n >= 200) {
      max_steady_250hz = std::max(max_steady_250hz, std::abs(out[0]));
    }
  }
  EXPECT_LT(max_steady_250hz, 0.03);

  // Reset() clears tare offset and in-progress tare while keeping LPF enabled.
  processor.StartTare(5);
  EXPECT_TRUE(processor.taring_in_progress);
  processor.Reset();
  EXPECT_FALSE(processor.taring_in_progress);
  EXPECT_TRUE(processor.lpf_enabled);
  const auto after_reset_first =
      processor.ProcessReading({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  EXPECT_NEAR(after_reset_first[0], 0.0, 1e-9);
  const auto after_reset_step =
      processor.ProcessReading({10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  EXPECT_GT(after_reset_step[0], 0.0);
  EXPECT_LT(after_reset_step[0], 1.0);

  // Non-finite cutoffs disable filtering cleanly instead of producing NaNs.
  processor.ConfigureLowpass(std::numeric_limits<double>::quiet_NaN(),
                             kSampleRateHz);
  EXPECT_FALSE(processor.lpf_enabled);
  const auto nan_guard_out =
      processor.ProcessReading({10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  EXPECT_NEAR(nan_guard_out[0], 10.0, 1e-6);
}

TEST(FanucHardwareModuleTest,
     ForceTorqueProcessorButterworthAllAxesAndMinus3DbCutoff) {
  FanucHardwareModule::ForceTorqueProcessor processor;
  constexpr double kSampleRateHz = 500.0;
  constexpr double kCutoffHz = 10.0;
  constexpr double kPi = 3.14159265358979323846;
  processor.ConfigureLowpass(kCutoffHz, kSampleRateHz);
  ASSERT_TRUE(processor.lpf_enabled);

  // Drive a 10 Hz (exact -3 dB cutoff) sinusoid on all 6 axes simultaneously
  // and verify every force and torque channel achieves 1/sqrt(2) (~0.7071).
  std::array<double, 6> max_at_fc{};
  for (int n = 0; n < 600; ++n) {
    const float s = static_cast<float>(
        10.0 * std::sin(2.0 * kPi * kCutoffHz * n / kSampleRateHz));
    const auto out = processor.ProcessReading({s, -s, s}, {s, -s, s});
    if (n >= 300) {
      for (size_t i = 0; i < 6; ++i) {
        max_at_fc[i] = std::max(max_at_fc[i], std::abs(out[i]));
      }
    }
  }
  for (size_t i = 0; i < 6; ++i) {
    EXPECT_NEAR(max_at_fc[i] / 10.0, std::sqrt(0.5), 0.02) << "axis=" << i;
  }

  // Passband (1 Hz) passes with < 0.05 dB attenuation across all 6 axes.
  processor.ResetFilter();
  std::array<double, 6> max_passband{};
  for (int n = 0; n < 1500; ++n) {
    const float s = static_cast<float>(
        10.0 * std::sin(2.0 * kPi * 1.0 * n / kSampleRateHz));
    const auto out = processor.ProcessReading({s, s, s}, {s, s, s});
    if (n >= 500) {
      for (size_t i = 0; i < 6; ++i) {
        max_passband[i] = std::max(max_passband[i], std::abs(out[i]));
      }
    }
  }
  for (size_t i = 0; i < 6; ++i) {
    EXPECT_GT(max_passband[i] / 10.0, 0.995) << "axis=" << i;
  }

  // 63.5 Hz stopband attenuation holds on torque axes as well as force axes.
  processor.ResetFilter();
  double max_torque_63hz = 0.0;
  for (int n = 0; n < 400; ++n) {
    const float ty = static_cast<float>(
        10.0 * std::sin(2.0 * kPi * 63.5 * n / kSampleRateHz));
    const auto out =
        processor.ProcessReading({0.0f, 0.0f, 0.0f}, {0.0f, ty, 0.0f});
    if (n >= 200) {
      max_torque_63hz = std::max(max_torque_63hz, std::abs(out[4]));
    }
  }
  EXPECT_LT(max_torque_63hz / 10.0, 0.035);

  // Unit step response crosses 50% near ~22 ms (11 ticks) and overshoots ~4.3%.
  processor.ResetFilter();
  (void)processor.ProcessReading({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  int first_half_step = -1;
  double max_step = 0.0;
  double final_step = 0.0;
  for (int n = 1; n <= 200; ++n) {
    const auto out =
        processor.ProcessReading({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    if (first_half_step < 0 && out[0] >= 0.5) {
      first_half_step = n;
    }
    max_step = std::max(max_step, out[0]);
    final_step = out[0];
  }
  EXPECT_GE(first_half_step, 10);
  EXPECT_LE(first_half_step, 13);
  EXPECT_GT(max_step, 1.03);
  EXPECT_LT(max_step, 1.06);
  EXPECT_NEAR(final_step, 1.0, 1e-4);
}

TEST(FanucHardwareModuleTest,
     ForceTorqueProcessorSupports250HzSampleRateAndEdgeCutoffs) {
  FanucHardwareModule::ForceTorqueProcessor processor;
  constexpr double kSampleRateHz = 250.0;
  constexpr double kCutoffHz = 10.0;
  constexpr double kPi = 3.14159265358979323846;
  processor.ConfigureLowpass(kCutoffHz, kSampleRateHz);
  ASSERT_TRUE(processor.lpf_enabled);

  // At fs = 250 Hz, 10 Hz cutoff achieves -3 dB and Nyquist (125 Hz) > 50 dB.
  double max_at_fc = 0.0;
  for (int n = 0; n < 400; ++n) {
    const float s = static_cast<float>(
        10.0 * std::sin(2.0 * kPi * kCutoffHz * n / kSampleRateHz));
    const auto out =
        processor.ProcessReading({s, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    if (n >= 200) {
      max_at_fc = std::max(max_at_fc, std::abs(out[0]));
    }
  }
  EXPECT_NEAR(max_at_fc / 10.0, std::sqrt(0.5), 0.02);

  processor.ResetFilter();
  double max_nyquist = 0.0;
  for (int n = 0; n < 200; ++n) {
    const float fx = (n % 2 == 0) ? 10.0f : -10.0f;
    const auto out =
        processor.ProcessReading({fx, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    if (n >= 100) {
      max_nyquist = std::max(max_nyquist, std::abs(out[0]));
    }
  }
  EXPECT_LT(max_nyquist / 10.0, 0.003);

  // Non-positive, non-finite, and >= 0.45*fs cutoffs disable filtering cleanly.
  for (double cutoff :
       {0.0, -5.0, std::numeric_limits<double>::infinity(), 112.5}) {
    processor.ConfigureLowpass(cutoff, kSampleRateHz);
    EXPECT_FALSE(processor.lpf_enabled) << "cutoff=" << cutoff;
    const auto out =
        processor.ProcessReading({7.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    EXPECT_NEAR(out[0], 7.5, 1e-6);
  }

  // StartTare clamps non-positive cycle counts to 1 cycle.
  for (int32_t cycles : {0, -5}) {
    processor.Reset();
    processor.StartTare(cycles);
    EXPECT_TRUE(processor.taring_in_progress);
    const auto out =
        processor.ProcessReading({4.0f, -2.0f, 1.0f}, {0.5f, -0.5f, 0.25f});
    EXPECT_FALSE(processor.taring_in_progress);
    for (size_t i = 0; i < 6; ++i) {
      EXPECT_NEAR(out[i], 0.0, 1e-6);
    }
  }
}

absl::Status InitWithFanucConfig(
    const intrinsic_proto::icon::FanucConfig& fanuc_config,
    double control_frequency_hz = 50.0) {
  intrinsic_proto::icon::HardwareModuleConfig config;
  config.set_control_frequency_hz(control_frequency_hz);
  if (!config.mutable_module_config()->PackFrom(fanuc_config)) {
    return absl::InternalError("Failed to pack FanucConfig.");
  }
  constexpr absl::string_view kModuleName = "test_fanuc";
  config.set_name(kModuleName);

  const std::string shared_memory_namespace =
      intrinsic::icon::UniqueMemoryNamespace();
  testing::NiceMock<intrinsic::icon::MockRealtimeClock> realtime_clock;
  intrinsic::icon::ModuleConfig module_config(config, shared_memory_namespace,
                                              &realtime_clock);
  INTR_ASSIGN_OR_RETURN(auto shm_manager,
                        intrinsic::icon::SharedMemoryManager::Create(
                            shared_memory_namespace, kModuleName));
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager);
  INTR_RETURN_IF_ERROR(interface_registry
                           .AdvertiseMutableInterface<intrinsic_fbs::IconState>(
                               intrinsic::icon::kIconStateInterfaceName)
                           .status());
  grpc::ServerBuilder builder;
  intrinsic::icon::HardwareModuleInitContext init_context(
      interface_registry, builder, module_config);

  FanucHardwareModule hardware_module;
  return hardware_module.Init(init_context);
}

TEST(FanucHardwareModuleTest,
     InitRejectsEmbeddedForceTorqueWithStrictProtocol) {
  intrinsic_proto::icon::FanucConfig fanuc_config;
  fanuc_config.set_controller_ip("127.0.0.1");
  fanuc_config.set_stream_motion_protocol(
      intrinsic_proto::icon::FanucConfig::STRICT_STREAM_MOTION_PROTOCOL);
  fanuc_config.mutable_embedded_force_torque();

  EXPECT_THAT(InitWithFanucConfig(fanuc_config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       testing::HasSubstr("embedded_force_torque")));
}

TEST(FanucHardwareModuleTest,
     InitRejectsInvalidEmbeddedForceTorqueLowpassCutoff) {
  const std::array<double, 4> invalid_cutoffs = {
      -1.0,
      std::numeric_limits<double>::quiet_NaN(),
      std::numeric_limits<double>::infinity(),
      // >= 0.45 * 50 Hz = 22.5 Hz.
      22.5,
  };
  for (double cutoff_hz : invalid_cutoffs) {
    intrinsic_proto::icon::FanucConfig fanuc_config;
    fanuc_config.set_controller_ip("127.0.0.1");
    fanuc_config.set_stream_motion_protocol(
        intrinsic_proto::icon::FanucConfig::
            AUTO_CLAMPING_STREAM_MOTION_PROTOCOL);
    fanuc_config.mutable_embedded_force_torque()->set_lowpass_cutoff_hz(
        cutoff_hz);
    EXPECT_THAT(
        InitWithFanucConfig(fanuc_config, /*control_frequency_hz=*/50.0),
        StatusIs(absl::StatusCode::kInvalidArgument,
                 testing::HasSubstr("lowpass_cutoff_hz")));
  }
}

TEST(FanucHardwareModuleTest, InitValidatesCutoffsAt250HzAnd500Hz) {
  for (double fs_hz : {250.0, 500.0}) {
    // Unset (default 10 Hz), explicit 0 Hz (passthrough), and valid cutoffs
    // pass config validation and proceed to OPC UA connection (which fails
    // without a server in this standalone helper).
    for (std::optional<double> cutoff_hz :
         {std::optional<double>(std::nullopt), std::optional<double>(0.0),
          std::optional<double>(10.0), std::optional<double>(20.0)}) {
      intrinsic_proto::icon::FanucConfig fanuc_config;
      fanuc_config.set_controller_ip("127.0.0.1");
      fanuc_config.set_stream_motion_protocol(
          intrinsic_proto::icon::FanucConfig::
              AUTO_CLAMPING_STREAM_MOTION_PROTOCOL);
      auto* ft_cfg = fanuc_config.mutable_embedded_force_torque();
      if (cutoff_hz.has_value()) {
        ft_cfg->set_lowpass_cutoff_hz(*cutoff_hz);
      }
      EXPECT_THAT(InitWithFanucConfig(fanuc_config, fs_hz),
                  StatusIs(absl::StatusCode::kInternal,
                           testing::HasSubstr("Connection error")))
          << "fs=" << fs_hz << " cutoff="
          << (cutoff_hz.has_value() ? std::to_string(*cutoff_hz) : "default");
    }

    // >= 0.45 * fs_hz is rejected at both 250 Hz (112.5) and 500 Hz (225.0).
    intrinsic_proto::icon::FanucConfig bad_config;
    bad_config.set_controller_ip("127.0.0.1");
    bad_config.set_stream_motion_protocol(
        intrinsic_proto::icon::FanucConfig::
            AUTO_CLAMPING_STREAM_MOTION_PROTOCOL);
    bad_config.mutable_embedded_force_torque()->set_lowpass_cutoff_hz(0.45 *
                                                                      fs_hz);
    EXPECT_THAT(InitWithFanucConfig(bad_config, fs_hz),
                StatusIs(absl::StatusCode::kInvalidArgument,
                         testing::HasSubstr("lowpass_cutoff_hz")));
  }
}

TEST_P(FanucHardwareModuleTestFixture, ForceTorqueInterfacesAdvertisedInInit) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));
  ASSERT_OK_AND_ASSIGN(
      const auto ft_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::ForceTorqueCommand>(
              "force_torque_command"));
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);
  EXPECT_EQ(ft_status->raw_status_code(), 0);
  EXPECT_FALSE(ft_command->retare());
}

TEST_P(FanucHardwareModuleTestFixture,
       RepeatedRetareUpdatesDoNotRestartInProgressTare) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));
  ASSERT_OK_AND_ASSIGN(
      auto ft_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::ForceTorqueCommand>(
              "force_torque_command"));

  stream_motion::GeneralizedStatus packet;
  packet.force_sensor_type = stream_motion::ForceSensorType::kEmbedded;
  packet.end_effector_force = {10.0f, 0.0f, 0.0f};
  packet.end_effector_torque = {0.0f, 0.0f, 0.0f};

  // Start a 3-cycle tare and keep publishing retare=true on every cycle.
  for (int i = 0; i < 3; ++i) {
    ft_command->mutate_retare(true);
    ft_command->mutate_num_taring_cycles(3);
    ft_command.UpdatedAt(intrinsic::Clock::now());
    hardware_module_->ProcessForceTorqueCommandTestOnly();
    hardware_module_->UpdateForceTorqueStatusTestOnly(packet);
    if (i < 2) {
      EXPECT_FALSE(ft_status->retare_completed());
    }
  }
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_NEAR(ft_status->wrench()->x(), 0.0, 1e-6);
}

TEST_P(FanucHardwareModuleTestFixture,
       ExternalForceSensorTypeRejectedAsEmbeddedAndLpfPersists) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  stream_motion::GeneralizedStatus external_packet;
  external_packet.force_sensor_type = stream_motion::ForceSensorType::kExternal;
  external_packet.end_effector_force = {5.0f, 0.0f, 0.0f};
  external_packet.end_effector_torque = {0.0f, 0.0f, 0.0f};
  hardware_module_->UpdateForceTorqueStatusTestOnly(external_packet);
  EXPECT_FALSE(ft_status->enabled());
  intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
  ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
  intrinsic_proto::icon::FanucInspectionData inspection_data;
  ASSERT_TRUE(
      hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
  EXPECT_FALSE(inspection_data.embedded_force_torque_active());
  EXPECT_EQ(inspection_data.force_sensor_type(),
            static_cast<uint32_t>(stream_motion::ForceSensorType::kExternal));

  // kUnavailable (0xFFFFFFFF) must not be clamped to 0 in inspection data.
  stream_motion::GeneralizedStatus unavailable_packet;
  unavailable_packet.force_sensor_type =
      stream_motion::ForceSensorType::kUnavailable;
  unavailable_packet.end_effector_force = {5.0f, 0.0f, 0.0f};
  unavailable_packet.end_effector_torque = {0.0f, 0.0f, 0.0f};
  hardware_module_->UpdateForceTorqueStatusTestOnly(unavailable_packet);
  EXPECT_FALSE(ft_status->enabled());
  ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
  ASSERT_TRUE(
      hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
  EXPECT_FALSE(inspection_data.embedded_force_torque_active());
  EXPECT_EQ(
      inspection_data.force_sensor_type(),
      static_cast<uint32_t>(stream_motion::ForceSensorType::kUnavailable));

  // Embedded packet 204 streaming keeps the 10 Hz LPF initialized across ticks.
  stream_motion::GeneralizedStatus embedded_packet;
  embedded_packet.force_sensor_type = stream_motion::ForceSensorType::kEmbedded;
  embedded_packet.end_effector_force = {0.0f, 0.0f, 0.0f};
  embedded_packet.end_effector_torque = {0.0f, 0.0f, 0.0f};
  hardware_module_->UpdateForceTorqueStatusTestOnly(embedded_packet);
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_NEAR(ft_status->wrench()->x(), 0.0, 1e-9);

  // A 10 N step is smoothed by the 10 Hz LPF (~2.07 N at the fixture's 50 Hz
  // control frequency) instead of passing through raw 10 N.
  embedded_packet.end_effector_force = {10.0f, 0.0f, 0.0f};
  hardware_module_->UpdateForceTorqueStatusTestOnly(embedded_packet);
  EXPECT_GT(ft_status->wrench()->x(), 0.0);
  EXPECT_LT(ft_status->wrench()->x(), 5.0);
}

class NoopAdioManager final : public AdioManagerInterface {
 public:
  absl::Status UpdateInputsNonRealtime(FanucOpcuaClient&) override {
    return absl::OkStatus();
  }
  intrinsic::icon::RealtimeStatus ReadInputsFromOpcuaBuffer() override {
    return intrinsic::icon::OkStatus();
  }
  void UpdateAllBlockTimestamps(absl::Time) override {}
  void ClearOpcuaBuffer() override {}
};

class FakeAutoClampingStreamMotionClient final
    : public stream_motion::StreamMotionClientInterface {
 public:
  FakeAutoClampingStreamMotionClient()
      : stream_motion::StreamMotionClientInterface("127.0.0.1", 0,
                                                   absl::Milliseconds(20)) {}

  absl::StatusOr<AdioManagerInterface*> CreateAdioManager(
      intrinsic::icon::HardwareInterfaceRegistry&,
      const intrinsic_proto::icon::FanucConfig&,
      const stream_motion::AdioCycleConfig&) override {
    return &adio_manager_;
  }

  intrinsic::icon::RealtimeStatus ConfigureForceSensor(
      stream_motion::ForceSensorType sensor_type,
      stream_motion::ForceSensorReset reset) override {
    last_sensor_type_.store(sensor_type, std::memory_order_relaxed);
    last_sensor_reset_.store(reset, std::memory_order_relaxed);
    configure_force_sensor_calls_.fetch_add(1, std::memory_order_relaxed);
    return intrinsic::icon::OkStatus();
  }

  intrinsic::icon::RealtimeStatus StartCommunication() override {
    start_communication_calls_.fetch_add(1, std::memory_order_relaxed);
    return intrinsic::icon::OkStatus();
  }

  intrinsic::icon::RealtimeStatus StopCommunication() override {
    return intrinsic::icon::OkStatus();
  }

  intrinsic::icon::RealtimeStatus WriteCommand(
      const stream_motion::GeneralizedCommand&) override {
    return intrinsic::icon::OkStatus();
  }

  intrinsic::icon::RealtimeStatusOr<stream_motion::GeneralizedStatus>
  ReadStatus(bool, bool, std::optional<absl::Time>& receive_time) override {
    if (!has_status_packet_.exchange(false, std::memory_order_acq_rel)) {
      return intrinsic::icon::DeadlineExceededError("No queued packet");
    }
    receive_time = next_receive_time_;
    return next_status_packet_;
  }

  intrinsic::icon::RealtimeStatusOr<stream_motion::Limits> ReadLimits(
      size_t num_joints) override {
    // Shape the limits like StreamMotionClientInterface::ReadLimits(): start
    // from unlimited limits and fill in velocity, acceleration and jerk.
    const auto fake_limits = FakeStreamMotionServer::MakeLimits(num_joints);
    stream_motion::Limits limits = {.max_tcp_speed = 4000.0};
    for (size_t l = 0; l < stream_motion::kNumLimitValues; ++l) {
      INTRINSIC_RT_ASSIGN_OR_RETURN(
          intrinsic::JointLimits entry,
          intrinsic::JointLimits::Unlimited(num_joints));
      entry.max_velocity = fake_limits[l].max_velocity;
      entry.max_acceleration = fake_limits[l].max_acceleration;
      entry.max_jerk = fake_limits[l].max_jerk;
      limits.zero_payload_limits[l] = entry;
      limits.max_payload_limits[l] = entry;
    }
    return limits;
  }

  intrinsic::icon::RealtimeStatusOr<stream_motion::CurrentCommandPosition>
  ReadCurrentCommandPosition(absl::Duration) override {
    return intrinsic::icon::UnimplementedError("Not supported");
  }

  void EnqueueStatusPacket(
      const stream_motion::GeneralizedStatus& packet,
      std::optional<absl::Time> receive_time = std::nullopt) {
    next_status_packet_ = packet;
    next_receive_time_ = receive_time;
    has_status_packet_.store(true, std::memory_order_release);
  }

  int ConfigureForceSensorCalls() const {
    return configure_force_sensor_calls_.load(std::memory_order_relaxed);
  }

  void ResetConfigureForceSensorCalls() {
    configure_force_sensor_calls_.store(0, std::memory_order_relaxed);
  }

  stream_motion::ForceSensorType LastSensorType() const {
    return last_sensor_type_.load(std::memory_order_relaxed);
  }

  stream_motion::ForceSensorReset LastSensorReset() const {
    return last_sensor_reset_.load(std::memory_order_relaxed);
  }

 private:
  NoopAdioManager adio_manager_;
  std::atomic<int> configure_force_sensor_calls_ = 0;
  std::atomic<int> start_communication_calls_ = 0;
  std::atomic<stream_motion::ForceSensorType> last_sensor_type_ =
      stream_motion::ForceSensorType::kUnselected;
  std::atomic<stream_motion::ForceSensorReset> last_sensor_reset_ =
      stream_motion::ForceSensorReset::kDoNothing;
  stream_motion::GeneralizedStatus next_status_packet_;
  std::optional<absl::Time> next_receive_time_;
  std::atomic<bool> has_status_packet_ = false;
};

stream_motion::GeneralizedStatus MakeForceTorqueStatusPacket(
    stream_motion::ForceSensorType sensor_type,
    std::array<float, 3> force = {0.0f, 0.0f, 0.0f},
    std::array<float, 3> torque = {0.0f, 0.0f, 0.0f}) {
  stream_motion::GeneralizedStatus packet;
  packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  packet.force_sensor_type = sensor_type;
  packet.end_effector_force = force;
  packet.end_effector_torque = torque;
  return packet;
}

class AutoClampingFanucHardwareModuleTestFixture
    : public FanucHardwareModuleTestFixture {
 protected:
  void ConfigureFanucConfig(
      intrinsic_proto::icon::FanucConfig& fanuc_config) override {
    fanuc_config.mutable_embedded_force_torque();
  }

  void BeforeInit(FanucHardwareModule& hardware_module) override {
    auto client = std::make_unique<FakeAutoClampingStreamMotionClient>();
    fake_client_ = client.get();
    hardware_module.SetMotionClientTestOnly(std::move(client));
  }

  void DriveIdleReconfigureToFailure() {
    const auto packet = MakeForceTorqueStatusPacket(
        stream_motion::ForceSensorType::kUnselected);
    constexpr int kTotalCyclesToFail =
        FanucHardwareModule::kMaxIdleFtReconfigureAttempts *
            (FanucHardwareModule::kFtReconfigureCooldownCycles + 1) +
        1;
    for (int i = 0; i < kTotalCyclesToFail; ++i) {
      hardware_module_->UpdateForceTorqueStatusTestOnly(packet);
    }
  }

  FakeAutoClampingStreamMotionClient* fake_client_ = nullptr;
};

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       IdleReconfigureRetriesEscalateAfterMaxAttemptsAndStopSending) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  const auto unselected_packet =
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected);
  fake_client_->ResetConfigureForceSensorCalls();

  // Attempts 1..kMaxIdleFtReconfigureAttempts each send packet 205 once,
  // followed by kFtReconfigureCooldownCycles quiet cycles with Ok status.
  for (int attempt = 1;
       attempt <= FanucHardwareModule::kMaxIdleFtReconfigureAttempts;
       ++attempt) {
    hardware_module_->UpdateForceTorqueStatusTestOnly(unselected_packet);
    EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), attempt);
    EXPECT_EQ(fake_client_->LastSensorType(),
              stream_motion::ForceSensorType::kEmbedded);
    EXPECT_EQ(fake_client_->LastSensorReset(),
              stream_motion::ForceSensorReset::kDoNothing);
    EXPECT_FALSE(ft_status->enabled());
    EXPECT_EQ(ft_status->status_code(),
              intrinsic_fbs::ForceSensorStatusCode::Ok);

    for (int c = 0; c < FanucHardwareModule::kFtReconfigureCooldownCycles;
         ++c) {
      hardware_module_->UpdateForceTorqueStatusTestOnly(unselected_packet);
      EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), attempt);
      EXPECT_EQ(ft_status->status_code(),
                intrinsic_fbs::ForceSensorStatusCode::Ok);
    }
  }

  // Once the 5th cooldown expires, escalate to GenericError without sending a
  // 6th packet 205, and send no further requests while failed.
  for (int i = 0;
       i < 2 * (FanucHardwareModule::kFtReconfigureCooldownCycles + 1); ++i) {
    hardware_module_->UpdateForceTorqueStatusTestOnly(unselected_packet);
    EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(),
              FanucHardwareModule::kMaxIdleFtReconfigureAttempts);
    EXPECT_FALSE(ft_status->enabled());
    EXPECT_EQ(ft_status->status_code(),
              intrinsic_fbs::ForceSensorStatusCode::GenericError);
  }

  // Receiving kEmbedded recovers to Ok and resets the retry budget.
  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kEmbedded));
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  fake_client_->ResetConfigureForceSensorCalls();
  hardware_module_->UpdateForceTorqueStatusTestOnly(unselected_packet);
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       MotionEnabledImmediatelyFaultsWhenForceSensorNotEmbedded) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  hardware_module_->SetMotionEnabledTestOnly(true);
  fake_client_->ResetConfigureForceSensorCalls();

  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 0);

  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kExternal));
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 0);
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       PrepareAndClearFaultsResetRetryStateAndRequestReconfigure) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));
  ASSERT_OK_AND_ASSIGN(
      auto ft_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::ForceTorqueCommand>(
              "force_torque_command"));

  // Populate UO bits on the fake OPC-UA server so SelectProgram(3) in
  // Prepare() and ClearFaults() observes active program 3 and SNACK.
  {
    intrinsic::opcua::WriteRequest req(kDiscreteInputsNodeId);
    std::vector<bool> uo_values(20, false);
    uo_values[10] = true;  // PNS bit 0 (+1)
    uo_values[11] = true;  // PNS bit 1 (+2) -> program 3
    uo_values[18] = true;  // SNACK acknowledgement
    ASSERT_TRUE(req.SetArrayValue(0, uo_values, /*offset=*/21000));
    ASSERT_EQ(
        raw_opcua_client_
            ->Write(
                req,
                intrinsic::opcua::OpcuaClient::OnConnectionError::kReturnError)
            .response.responseHeader.serviceResult,
        UA_STATUSCODE_GOOD);
  }

  // Drive into idle failure and leave an in-progress tare pending.
  DriveIdleReconfigureToFailure();
  ASSERT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  ft_command->mutate_retare(true);
  ft_command->mutate_num_taring_cycles(5);
  ft_command.UpdatedAt(intrinsic::Clock::now());
  hardware_module_->ProcessForceTorqueCommandTestOnly();
  ASSERT_FALSE(ft_status->retare_completed());

  // Prepare() with an initial packet resets retry + tare state and sends
  // packet 205 directly, so a subsequent non-embedded packet starts fresh
  // instead of immediately faulting.
  fake_client_->ResetConfigureForceSensorCalls();
  fake_client_->EnqueueStatusPacket(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  ASSERT_OK(hardware_module_->Prepare());
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_FALSE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 2);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  // Confirm LPF coefficients survived Prepare() reset (10 N step is smoothed).
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {0.0f, 0.0f, 0.0f}));
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  EXPECT_GT(ft_status->wrench()->x(), 0.0);
  EXPECT_LT(ft_status->wrench()->x(), 5.0);

  // Prepare() without an initial packet defers packet 205 via
  // ft_reconfigure_requested_. Prepare() counts any packet younger than 100 ms
  // as the initial packet, so let the packet from the first Prepare() age out.
  absl::SleepFor(absl::Milliseconds(200));
  fake_client_->ResetConfigureForceSensorCalls();
  ASSERT_OK(hardware_module_->Prepare());
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 0);
  EXPECT_TRUE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());

  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_FALSE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  // ClearFaults() after an idle failure requests reconfigure and resets the
  // retry budget so the next non-embedded packet recovers to Ok.
  DriveIdleReconfigureToFailure();
  ASSERT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  fake_client_->ResetConfigureForceSensorCalls();
  ASSERT_OK(hardware_module_->ClearFaults());
  EXPECT_TRUE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());

  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_FALSE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  // If packets are paused after ClearFaults(), the next idle ReadStatus()
  // immediately clears GenericError and any pending tare so ICON does not
  // re-fault before packet 204 streaming resumes.
  DriveIdleReconfigureToFailure();
  ASSERT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  ft_command->mutate_retare(true);
  ft_command->mutate_num_taring_cycles(5);
  ft_command.UpdatedAt(intrinsic::Clock::now());
  hardware_module_->ProcessForceTorqueCommandTestOnly();
  ASSERT_FALSE(ft_status->retare_completed());
  fake_client_->ResetConfigureForceSensorCalls();
  ASSERT_OK(hardware_module_->ClearFaults());
  EXPECT_TRUE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());
  ASSERT_OK(hardware_module_->ReadStatus());
  EXPECT_FALSE(hardware_module_->ForceTorqueReconfigureRequestedTestOnly());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 0);
  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  EXPECT_OK(hardware_module_->Shutdown());
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       ShutdownClearsInspectionAndRetryAndTareState) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));
  ASSERT_OK_AND_ASSIGN(
      auto ft_command,
      interface_registry
          .GetMutableInterfaceHandle<intrinsic_fbs::ForceTorqueCommand>(
              "force_torque_command"));

  // Apply a 1-cycle tare at 10 N, then start a second in-progress tare and
  // verify inspection data reflects active embedded F/T.
  ft_command->mutate_retare(true);
  ft_command->mutate_num_taring_cycles(1);
  ft_command.UpdatedAt(intrinsic::Clock::now());
  hardware_module_->ProcessForceTorqueCommandTestOnly();
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  ASSERT_NEAR(ft_status->wrench()->x(), 0.0, 1e-6);

  ft_command->mutate_retare(true);
  ft_command->mutate_num_taring_cycles(5);
  ft_command.UpdatedAt(intrinsic::Clock::now());
  hardware_module_->ProcessForceTorqueCommandTestOnly();
  ASSERT_FALSE(ft_status->retare_completed());

  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
    ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
    intrinsic_proto::icon::FanucInspectionData inspection_data;
    ASSERT_TRUE(
        hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
    EXPECT_TRUE(inspection_data.embedded_force_torque_active());
    EXPECT_EQ(inspection_data.force_sensor_type(),
              static_cast<uint32_t>(stream_motion::ForceSensorType::kEmbedded));
  }

  // Shutdown() clears inspection flags, tare offset, in-progress tare, and
  // retry failure state.
  DriveIdleReconfigureToFailure();
  ASSERT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
  ASSERT_OK(hardware_module_->Shutdown());
  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
    ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
    intrinsic_proto::icon::FanucInspectionData inspection_data;
    ASSERT_TRUE(
        hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
    EXPECT_FALSE(inspection_data.embedded_force_torque_active());
    EXPECT_EQ(inspection_data.force_sensor_type(), 0u);
  }
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  // After Shutdown(), retry state is cleared (first non-embedded packet is Ok)
  // and tare offset/progress are cleared (10 N reads as 10 N, not 0 N).
  fake_client_->ResetConfigureForceSensorCalls();
  hardware_module_->UpdateForceTorqueStatusTestOnly(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected));
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 1);
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(ft_status->retare_completed());
  EXPECT_NEAR(ft_status->wrench()->x(), 10.0, 1e-6);
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       ReadStatusResetsFilterAfterMoreThan25MissingPackets) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  // Seed the LPF at 0 N, then step to 10 N (LPF smooths below 5 N).
  fake_client_->EnqueueStatusPacket(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {0.0f, 0.0f, 0.0f}));
  ASSERT_OK(hardware_module_->ReadMotionStatusTestOnly());
  ASSERT_OK(hardware_module_->ReadStatus());
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_NEAR(ft_status->wrench()->x(), 0.0, 1e-6);

  fake_client_->EnqueueStatusPacket(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  ASSERT_OK(hardware_module_->ReadMotionStatusTestOnly());
  ASSERT_OK(hardware_module_->ReadStatus());
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_GT(ft_status->wrench()->x(), 0.0);
  EXPECT_LT(ft_status->wrench()->x(), 5.0);

  // Deliver a packet older than 25 cycles (at 50 Hz, 25 cycles = 500 ms).
  fake_client_->EnqueueStatusPacket(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kEmbedded,
                                  {10.0f, 0.0f, 0.0f}),
      absl::Now() - absl::Milliseconds(600));
  ASSERT_OK(hardware_module_->ReadMotionStatusTestOnly());
  ASSERT_OK(hardware_module_->ReadStatus());
  EXPECT_FALSE(ft_status->enabled());
  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
    ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
    intrinsic_proto::icon::FanucInspectionData inspection_data;
    ASSERT_TRUE(
        hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
    EXPECT_FALSE(inspection_data.embedded_force_torque_active());
  }

  // Next fresh packet snaps bump-free directly to 10 N, confirming ReadStatus()
  // reset the LPF during the >25-cycle missing-packet window.
  fake_client_->EnqueueStatusPacket(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  ASSERT_OK(hardware_module_->ReadMotionStatusTestOnly());
  ASSERT_OK(hardware_module_->ReadStatus());
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_NEAR(ft_status->wrench()->x(), 10.0, 1e-6);
  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
    ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
    intrinsic_proto::icon::FanucInspectionData inspection_data;
    ASSERT_TRUE(
        hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
    EXPECT_TRUE(inspection_data.embedded_force_torque_active());
  }

  // Missing packets while motion is enabled also mark F/T disabled and
  // inactive on the faulting cycle.
  fake_client_->EnqueueStatusPacket(
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kEmbedded,
                                  {10.0f, 0.0f, 0.0f}),
      absl::Now() - absl::Milliseconds(600));
  ASSERT_OK(hardware_module_->ReadMotionStatusTestOnly());
  hardware_module_->SetMotionEnabledTestOnly(true);
  EXPECT_FALSE(hardware_module_->ReadStatus().ok());
  EXPECT_FALSE(ft_status->enabled());
  {
    intrinsic_proto::icon::v1::HardwareModuleInspectionData hwm_inspection;
    ASSERT_OK(hardware_module_->ProvideInspectionData(hwm_inspection));
    intrinsic_proto::icon::FanucInspectionData inspection_data;
    ASSERT_TRUE(
        hwm_inspection.hardware_specific_data().UnpackTo(&inspection_data));
    EXPECT_FALSE(inspection_data.embedded_force_torque_active());
  }
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       MissingForceFieldsInStatusPacketReportsErrorWhenEnabled) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  stream_motion::GeneralizedStatus no_force_packet;
  no_force_packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  hardware_module_->UpdateForceTorqueStatusTestOnly(no_force_packet);
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);
}

TEST_P(AutoClampingFanucHardwareModuleTestFixture,
       NonFiniteWrenchReadingFaultsAndRecoversWithoutPoisoningFilter) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {5.0f, 0.0f, 0.0f}));
  ASSERT_TRUE(ft_status->enabled());
  ASSERT_NEAR(ft_status->wrench()->x(), 5.0, 1e-6);

  // A corrupted NaN sample faults and resets the filter without poisoning it.
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded,
      {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}));
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(),
            intrinsic_fbs::ForceSensorStatusCode::GenericError);

  // Next finite reading recovers bump-free to exact 10 N.
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);
  EXPECT_NEAR(ft_status->wrench()->x(), 10.0, 1e-6);
}

INSTANTIATE_TEST_SUITE_P(
    StreamMotionProtocols, FanucHardwareModuleTestFixture,
    ::testing::Values(
        intrinsic_proto::icon::FanucConfig::STRICT_STREAM_MOTION_PROTOCOL,
        intrinsic_proto::icon::FanucConfig::
            AUTO_CLAMPING_STREAM_MOTION_PROTOCOL),
    [](const ::testing::TestParamInfo<
        intrinsic_proto::icon::FanucConfig::StreamMotionProtocol>& info) {
      return intrinsic_proto::icon::FanucConfig::StreamMotionProtocol_Name(
          info.param);
    });

// Packet 205 (force sensor configuration) only exists in the auto-clamping
// Stream Motion protocol.
INSTANTIATE_TEST_SUITE_P(
    AutoClampingStreamMotionProtocol,
    AutoClampingFanucHardwareModuleTestFixture,
    ::testing::Values(intrinsic_proto::icon::FanucConfig::
                          AUTO_CLAMPING_STREAM_MOTION_PROTOCOL),
    [](const ::testing::TestParamInfo<
        intrinsic_proto::icon::FanucConfig::StreamMotionProtocol>& info) {
      return intrinsic_proto::icon::FanucConfig::StreamMotionProtocol_Name(
          info.param);
    });

// Same fake client, but `embedded_force_torque` is not set.
class AutoClampingWithoutEmbeddedForceTorqueTestFixture
    : public AutoClampingFanucHardwareModuleTestFixture {
 protected:
  void ConfigureFanucConfig(intrinsic_proto::icon::FanucConfig&) override {}
};

TEST_P(AutoClampingWithoutEmbeddedForceTorqueTestFixture,
       NeverSelectsEmbeddedSensorUnlessConfigured) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  // With `embedded_force_torque` set, these idle packets would trigger
  // packet 205 retries.
  const auto unselected_packet =
      MakeForceTorqueStatusPacket(stream_motion::ForceSensorType::kUnselected);
  for (int i = 0; i < 2 * FanucHardwareModule::kFtReconfigureCooldownCycles;
       ++i) {
    hardware_module_->UpdateForceTorqueStatusTestOnly(unselected_packet);
  }
  EXPECT_EQ(fake_client_->ConfigureForceSensorCalls(), 0);
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);

  // Packets without force fields (e.g. protocol v3) stay Ok when unset.
  stream_motion::GeneralizedStatus no_force_packet;
  no_force_packet.status = stream_motion::Status(kStatusReadyToReceiveCommand);
  hardware_module_->UpdateForceTorqueStatusTestOnly(no_force_packet);
  EXPECT_FALSE(ft_status->enabled());
  EXPECT_EQ(ft_status->status_code(), intrinsic_fbs::ForceSensorStatusCode::Ok);
}

INSTANTIATE_TEST_SUITE_P(
    AutoClampingStreamMotionProtocol,
    AutoClampingWithoutEmbeddedForceTorqueTestFixture,
    ::testing::Values(intrinsic_proto::icon::FanucConfig::
                          AUTO_CLAMPING_STREAM_MOTION_PROTOCOL),
    [](const ::testing::TestParamInfo<
        intrinsic_proto::icon::FanucConfig::StreamMotionProtocol>& info) {
      return intrinsic_proto::icon::FanucConfig::StreamMotionProtocol_Name(
          info.param);
    });

// Same fake client, with `embedded_force_torque.lowpass_cutoff_hz = 0`
// (filtering disabled).
class AutoClampingUnfilteredForceTorqueTestFixture
    : public AutoClampingFanucHardwareModuleTestFixture {
 protected:
  void ConfigureFanucConfig(
      intrinsic_proto::icon::FanucConfig& fanuc_config) override {
    fanuc_config.mutable_embedded_force_torque()->set_lowpass_cutoff_hz(0.0);
  }
};

TEST_P(AutoClampingUnfilteredForceTorqueTestFixture,
       ZeroLowpassCutoffDisablesFiltering) {
  intrinsic::icon::HardwareInterfaceRegistry interface_registry(*shm_manager_);
  ASSERT_OK_AND_ASSIGN(
      const auto ft_status,
      interface_registry.GetInterfaceHandle<intrinsic_fbs::ForceTorqueStatus>(
          "force_torque_status"));

  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {0.0f, 0.0f, 0.0f}));
  EXPECT_NEAR(ft_status->wrench()->x(), 0.0, 1e-6);

  // With filtering disabled, a 10 N step passes through immediately.
  hardware_module_->UpdateForceTorqueStatusTestOnly(MakeForceTorqueStatusPacket(
      stream_motion::ForceSensorType::kEmbedded, {10.0f, 0.0f, 0.0f}));
  EXPECT_NEAR(ft_status->wrench()->x(), 10.0, 1e-6);
}

INSTANTIATE_TEST_SUITE_P(
    AutoClampingStreamMotionProtocol,
    AutoClampingUnfilteredForceTorqueTestFixture,
    ::testing::Values(intrinsic_proto::icon::FanucConfig::
                          AUTO_CLAMPING_STREAM_MOTION_PROTOCOL),
    [](const ::testing::TestParamInfo<
        intrinsic_proto::icon::FanucConfig::StreamMotionProtocol>& info) {
      return intrinsic_proto::icon::FanucConfig::StreamMotionProtocol_Name(
          info.param);
    });

}  // namespace

}  // namespace fanuc
