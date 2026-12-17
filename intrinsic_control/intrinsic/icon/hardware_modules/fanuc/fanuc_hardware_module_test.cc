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

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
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
  }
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

}  // namespace

}  // namespace fanuc
