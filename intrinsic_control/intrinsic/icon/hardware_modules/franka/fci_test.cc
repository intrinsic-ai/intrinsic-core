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

#include "intrinsic/icon/hardware_modules/franka/fci.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "franka/control_types.h"
#include "franka/duration.h"
#include "franka/robot_state.h"
#include "grpcpp/server_builder.h"
#include "internal/testing.h"
#include "intrinsic/icon/hal/default_hardware_interfaces.h"  // IWYU pragma: keep
#include "intrinsic/icon/hal/hardware_module_proxy.h"
#include "intrinsic/icon/hal/hardware_module_runtime.h"
#include "intrinsic/icon/hal/interfaces/hardware_module_state.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_command.fbs.h"
#include "intrinsic/icon/hal/interfaces/joint_state.fbs.h"
#include "intrinsic/icon/hal/module_config.h"
#include "intrinsic/icon/hal/proto/hardware_module_config.pb.h"
#include "intrinsic/icon/hardware_modules/franka/fci.pb.h"
#include "intrinsic/icon/hardware_modules/franka/fci_robot_interface.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/testing/malloc_test.h"
#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/duration.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/proto/parse_text_proto.h"

namespace intrinsic::fci {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic::icon::HardwareModuleProxy;
using ::intrinsic::icon::HardwareModuleRuntime;
using ::intrinsic::icon::ModuleConfig;
using ::intrinsic::icon::SharedMemoryManager;
using ::intrinsic::icon::UniqueMemoryNamespace;
using ::testing::_;
using ::testing::DoubleNear;
using ::testing::HasSubstr;
using ::testing::Return;

constexpr absl::string_view kValidFciConfig = R"pb(
  name: "franka_hwm"
  drives_realtime_clock: false
  control_period_ns: 1000000
  module_config {
    [type.googleapis.com/intrinsic_proto.icon.FciConfig] {
      ip_addr: "192.170.10.4"
      enable_automatic_error_recovery_at_start: true
      collision_behavior {
        lower_torque_thresholds_acceleration: [
          100,
          100,
          100,
          100,
          100,
          100,
          100
        ]
        upper_torque_thresholds_acceleration: [
          100,
          100,
          100,
          100,
          100,
          100,
          100
        ]
        lower_torque_thresholds_nominal: [ 100, 100, 100, 100, 100, 100, 100 ]
        upper_torque_thresholds_nominal: [ 100, 100, 100, 100, 100, 100, 100 ]
        lower_force_thresholds_acceleration: [ 100, 100, 100, 100, 100, 100 ]
        upper_force_thresholds_acceleration: [ 100, 100, 100, 100, 100, 100 ]
        lower_force_thresholds_nominal: [ 100, 100, 100, 100, 100, 100 ]
        upper_force_thresholds_nominal: [ 100, 100, 100, 100, 100, 100 ]
      }
    }
  }
)pb";

using ControlCallback = std::function<::franka::Torques(
    const std::function<bool()>&, const ::franka::RobotState&,
    ::franka::Duration)>;
using ErrorCallback = std::function<void(icon::RealtimeStatus)>;

class MockRobot : public ::intrinsic::franka::RobotInterface {
 public:
  MOCK_METHOD(absl::Status, automaticErrorRecovery, (), (override));
  MOCK_METHOD(absl::Status, setCollisionBehavior,
              ((const std::array<double, 7>&), (const std::array<double, 7>&),
               (const std::array<double, 7>&), (const std::array<double, 7>&),
               (const std::array<double, 6>&), (const std::array<double, 6>&),
               (const std::array<double, 6>&), (const std::array<double, 6>&)),
              (override));
  MOCK_METHOD(absl::StatusOr<::franka::RobotState>, readOnce, (), (override));
  MOCK_METHOD(absl::Status, StartControl,
              (ControlCallback, ErrorCallback, bool, double), (override));
  MOCK_METHOD(absl::Status, Stop, (), (override));
};

absl::Status RunInitWithConfig(
    const intrinsic_proto::icon::HardwareModuleConfig& config) {
  std::string memory_namespace = UniqueMemoryNamespace();
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);
  auto module = std::make_unique<FciHwModule>(
      [](const std::string&, ::franka::RealtimeConfig)
          -> absl::StatusOr<
              std::unique_ptr<::intrinsic::franka::RobotInterface>> {
        return std::make_unique<MockRobot>();
      });
  auto shm_manager =
      SharedMemoryManager::Create(memory_namespace, config.name());
  if (!shm_manager.ok()) return shm_manager.status();
  auto module_runtime = HardwareModuleRuntime::Create(
      std::move(*shm_manager), {
                                   /*realtime_clock=*/nullptr,
                                   std::move(module),
                                   module_config,
                               });
  if (!module_runtime.ok()) return module_runtime.status();
  grpc::ServerBuilder server_builder;
  return (*module_runtime)->Run(server_builder);
}

void EnableMotionSync(HardwareModuleProxy& proxy) {
  auto enable_request = proxy.EnableMotionAsync();
  ASSERT_TRUE(enable_request.ok()) << enable_request.status().message();
  while (!enable_request.value().Ready()) {
    ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  }
  ASSERT_TRUE(enable_request.value().WaitUntil(absl::InfiniteFuture()).ok());
}

void DisableMotionSync(HardwareModuleProxy& proxy) {
  auto disable_request = proxy.DisableMotionAsync();
  ASSERT_TRUE(disable_request.ok()) << disable_request.status().message();
  while (!disable_request.value().Ready()) {
    ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  }
  ASSERT_TRUE(disable_request.value().WaitUntil(absl::InfiniteFuture()).ok());
}

TEST(FciHwModuleTest, RejectsEmptyIpAddr) {
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  intrinsic_proto::icon::FciConfig fci_config;
  ASSERT_TRUE(config.module_config().UnpackTo(&fci_config));
  fci_config.clear_ip_addr();
  config.mutable_module_config()->PackFrom(fci_config);
  EXPECT_THAT(
      RunInitWithConfig(config),
      StatusIs(absl::StatusCode::kInvalidArgument, HasSubstr("ip_addr")));
}

TEST(FciHwModuleTest, RejectsInvalidCollisionBehavior) {
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  intrinsic_proto::icon::FciConfig fci_config;
  ASSERT_TRUE(config.module_config().UnpackTo(&fci_config));
  fci_config.mutable_collision_behavior()->set_lower_torque_thresholds_nominal(
      0, 200.0);
  fci_config.mutable_collision_behavior()->set_upper_torque_thresholds_nominal(
      0, 100.0);
  config.mutable_module_config()->PackFrom(fci_config);
  EXPECT_THAT(RunInitWithConfig(config),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("lower_torque_thresholds_nominal")));
}

TEST(FciHwModuleTest, LifecycleReadStatusAndApplyTorqueCommand) {
  std::string memory_namespace = UniqueMemoryNamespace();
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);

  ControlCallback captured_callback;

  ::franka::RobotState initial_state;
  initial_state.q = {0.1, 0.2, 0.3, -1.0, 0.4, 0.5, 0.6};
  initial_state.dq = {0.01, 0.02, 0.03, 0.04, 0.05, 0.06, 0.07};
  initial_state.tau_J = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};

  auto mock_robot = std::make_unique<MockRobot>();
  MockRobot* mock_robot_ptr = mock_robot.get();

  EXPECT_CALL(*mock_robot_ptr, automaticErrorRecovery())
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, setCollisionBehavior(_, _, _, _, _, _, _, _))
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, readOnce()).WillOnce(Return(initial_state));
  EXPECT_CALL(*mock_robot_ptr, StartControl(_, _, _, _))
      .WillOnce([&](auto cb, auto, bool, double) {
        captured_callback = std::move(cb);
        return absl::OkStatus();
      });
  EXPECT_CALL(*mock_robot_ptr, Stop()).WillOnce(Return(absl::OkStatus()));

  auto module = std::make_unique<FciHwModule>(
      [&mock_robot](const std::string& addr,
                    ::franka::RealtimeConfig realtime_config)
          -> absl::StatusOr<
              std::unique_ptr<::intrinsic::franka::RobotInterface>> {
        EXPECT_EQ(addr, "192.170.10.4");
        EXPECT_EQ(realtime_config, ::franka::RealtimeConfig::kIgnore);
        return std::move(mock_robot);
      });

  ASSERT_OK_AND_ASSIGN(auto shm_manager, SharedMemoryManager::Create(
                                             memory_namespace, config.name()));
  ASSERT_OK_AND_ASSIGN(auto module_runtime, HardwareModuleRuntime::Create(
                                                std::move(shm_manager),
                                                {
                                                    /*realtime_clock=*/nullptr,
                                                    std::move(module),
                                                    module_config,
                                                }));

  grpc::ServerBuilder server_builder;
  ASSERT_THAT(module_runtime->Run(server_builder), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto proxy, HardwareModuleProxy::Create(memory_namespace, config.name()));
  ASSERT_THAT(proxy.Connect(absl::Seconds(5)), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto joint_pos_state,
      proxy.GetHardwareInterface<intrinsic_fbs::JointPositionState>(
          "joint_position_state"));
  ASSERT_OK_AND_ASSIGN(
      auto joint_vel_state,
      proxy.GetHardwareInterface<intrinsic_fbs::JointVelocityState>(
          "joint_velocity_state"));
  ASSERT_OK_AND_ASSIGN(
      auto joint_acc_state,
      proxy.GetHardwareInterface<intrinsic_fbs::JointAccelerationState>(
          "joint_acceleration_state"));
  ASSERT_OK_AND_ASSIGN(
      auto joint_torque_state,
      proxy.GetHardwareInterface<intrinsic_fbs::JointTorqueState>(
          "joint_torque_state"));
  ASSERT_OK_AND_ASSIGN(
      auto joint_torque_cmd,
      proxy.GetMutableHardwareInterface<intrinsic_fbs::JointTorqueCommand>(
          "joint_torque_command"));
  // joint_position_command is not advertised (ICON handles position-to-torque
  // control via ArmPositionPidTorqueControllerConfig).
  EXPECT_THAT(
      proxy.GetMutableHardwareInterface<intrinsic_fbs::JointPositionCommand>(
          "joint_position_command"),
      StatusIs(absl::StatusCode::kNotFound));

  ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  ASSERT_TRUE(captured_callback);

  EnableMotionSync(proxy);

  // ReadStatus reflects the initial readOnce() state, including zeroed
  // joint_acceleration_state with a valid timestamp.
  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_GT(joint_acc_state.LastUpdatedTime(), Time());
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(joint_pos_state->position()->Get(i),
                DoubleNear(initial_state.q[i], 1e-9));
    EXPECT_THAT(joint_vel_state->velocity()->Get(i),
                DoubleNear(initial_state.dq[i], 1e-9));
    EXPECT_THAT(joint_acc_state->acceleration()->Get(i), DoubleNear(0.0, 1e-9));
    EXPECT_THAT(joint_torque_state->torque()->Get(i),
                DoubleNear(initial_state.tau_J[i], 1e-9));
  }

  // Send a torque command and verify the cyclic callback forwards it without
  // heap allocations. Add a small forward timestamp margin to avoid flakes
  // under slow CI/RBE scheduling.
  const std::array<double, 7> expected_torques = {1.5, -2.5, 3.5, -4.5,
                                                  0.5, -0.5, 0.25};
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    joint_torque_cmd->mutable_torque()->Mutate(i, expected_torques[i]);
  }
  joint_torque_cmd.UpdatedAt(Clock::Now() + Milliseconds(50));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());

  auto never_exit = []() { return false; };
  // Warm up state transition logging on the first tick, then verify zero
  // allocations in steady state.
  ::franka::Torques result =
      captured_callback(never_exit, initial_state, ::franka::Duration(1));
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(result.tau_J[i], DoubleNear(expected_torques[i], 1e-9));
  }

  // Initialize MallocGuard GOT hooks before timestamping the command so hook
  // installation does not push the command past the 5 ms stale window.
  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  joint_torque_cmd.UpdatedAt(Clock::Now() + Milliseconds(100));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());
  IF_INTRINSIC_MALLOC_TEST_INIT_COUNTER();
  result = captured_callback(never_exit, initial_state, ::franka::Duration(1));
  IF_INTRINSIC_MALLOC_TEST_EXPECT_NO_ALLOCATIONS();
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(result.tau_J[i], DoubleNear(expected_torques[i], 1e-9));
  }

  // Disabling motion calls Disabled() which immediately clears the command
  // buffer and switches to zero (gravity-compensated) torque without waiting
  // for the 5 ms stale timeout.
  DisableMotionSync(proxy);
  ::franka::Torques zero_torque_result =
      captured_callback(never_exit, initial_state, ::franka::Duration(1));
  EXPECT_FALSE(zero_torque_result.motion_finished);
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(zero_torque_result.tau_J[i], DoubleNear(0.0, 1e-9));
  }

  ASSERT_THAT(proxy.Deactivate(absl::InfiniteFuture()), IsOk());
}

TEST(FciHwModuleTest, StaleTorqueCommandFallsBackToZeroTorque) {
  std::string memory_namespace = UniqueMemoryNamespace();
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);

  ControlCallback captured_callback;
  ::franka::RobotState state;
  state.q = {0.1, 0.2, 0.3, -1.0, 0.4, 0.5, 0.6};
  state.dq = {0.1, -0.1, 0.2, -0.2, 0.0, 0.0, 0.0};

  auto mock_robot = std::make_unique<MockRobot>();
  MockRobot* mock_robot_ptr = mock_robot.get();
  EXPECT_CALL(*mock_robot_ptr, automaticErrorRecovery())
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, setCollisionBehavior(_, _, _, _, _, _, _, _))
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, readOnce()).WillOnce(Return(state));
  EXPECT_CALL(*mock_robot_ptr, StartControl(_, _, _, _))
      .WillOnce([&](auto cb, auto, bool, double) {
        captured_callback = std::move(cb);
        return absl::OkStatus();
      });
  EXPECT_CALL(*mock_robot_ptr, Stop()).WillOnce(Return(absl::OkStatus()));

  auto module = std::make_unique<FciHwModule>(
      [&mock_robot](const std::string&, ::franka::RealtimeConfig)
          -> absl::StatusOr<
              std::unique_ptr<::intrinsic::franka::RobotInterface>> {
        return std::move(mock_robot);
      });

  ASSERT_OK_AND_ASSIGN(auto shm_manager, SharedMemoryManager::Create(
                                             memory_namespace, config.name()));
  ASSERT_OK_AND_ASSIGN(auto module_runtime, HardwareModuleRuntime::Create(
                                                std::move(shm_manager),
                                                {
                                                    /*realtime_clock=*/nullptr,
                                                    std::move(module),
                                                    module_config,
                                                }));

  grpc::ServerBuilder server_builder;
  ASSERT_THAT(module_runtime->Run(server_builder), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto proxy, HardwareModuleProxy::Create(memory_namespace, config.name()));
  ASSERT_THAT(proxy.Connect(absl::Seconds(5)), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto joint_torque_cmd,
      proxy.GetMutableHardwareInterface<intrinsic_fbs::JointTorqueCommand>(
          "joint_torque_command"));

  ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  EnableMotionSync(proxy);

  auto never_exit = []() { return false; };

  // Before any command arrives, zero (gravity-compensated) torque is sent.
  ::franka::Torques idle_torques =
      captured_callback(never_exit, state, ::franka::Duration(1));
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(idle_torques.tau_J[i], DoubleNear(0.0, 1e-9));
  }

  // A fresh torque command is forwarded verbatim.
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    joint_torque_cmd->mutable_torque()->Mutate(i, 2.5);
  }
  joint_torque_cmd.UpdatedAt(Clock::Now() + Milliseconds(50));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());
  ::franka::Torques active_torques =
      captured_callback(never_exit, state, ::franka::Duration(1));
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(active_torques.tau_J[i], DoubleNear(2.5, 1e-9));
  }

  // Once the command becomes briefly stale (> 5 ms, <= 50 ms), torque falls
  // back to zero without immediately stopping the control loop.
  joint_torque_cmd.UpdatedAt(Clock::Now() - Milliseconds(10));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());
  ::franka::Torques stale_torques =
      captured_callback(never_exit, state, ::franka::Duration(1));
  EXPECT_FALSE(stale_torques.motion_finished);
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(stale_torques.tau_J[i], DoubleNear(0.0, 1e-9));
  }
  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kMotionEnabled);

  // If commands remain stale beyond 50 ms, stop the control loop and fault.
  joint_torque_cmd.UpdatedAt(Clock::Now() - Milliseconds(60));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());
  ::franka::Torques timed_out_torques =
      captured_callback(never_exit, state, ::franka::Duration(1));
  EXPECT_TRUE(timed_out_torques.motion_finished);
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(timed_out_torques.tau_J[i], DoubleNear(0.0, 1e-9));
  }
  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kFaulted);
  EXPECT_THAT(reinterpret_cast<const char*>(
                  proxy.GetHardwareModuleState()->message()->Data()),
              HasSubstr("50ms"));

  ASSERT_THAT(proxy.Deactivate(absl::InfiniteFuture()), IsOk());
}

TEST(FciHwModuleTest, RejectsNonFiniteCommands) {
  std::string memory_namespace = UniqueMemoryNamespace();
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);

  ControlCallback captured_callback;
  ::franka::RobotState state;
  auto mock_robot = std::make_unique<MockRobot>();
  MockRobot* mock_robot_ptr = mock_robot.get();
  EXPECT_CALL(*mock_robot_ptr, automaticErrorRecovery())
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, setCollisionBehavior(_, _, _, _, _, _, _, _))
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, readOnce()).WillOnce(Return(state));
  EXPECT_CALL(*mock_robot_ptr, StartControl(_, _, _, _))
      .WillOnce([&](auto cb, auto, bool, double) {
        captured_callback = std::move(cb);
        return absl::OkStatus();
      });
  EXPECT_CALL(*mock_robot_ptr, Stop()).WillOnce(Return(absl::OkStatus()));

  auto module = std::make_unique<FciHwModule>(
      [&mock_robot](const std::string&, ::franka::RealtimeConfig)
          -> absl::StatusOr<
              std::unique_ptr<::intrinsic::franka::RobotInterface>> {
        return std::move(mock_robot);
      });

  ASSERT_OK_AND_ASSIGN(auto shm_manager, SharedMemoryManager::Create(
                                             memory_namespace, config.name()));
  ASSERT_OK_AND_ASSIGN(auto module_runtime, HardwareModuleRuntime::Create(
                                                std::move(shm_manager),
                                                {
                                                    /*realtime_clock=*/nullptr,
                                                    std::move(module),
                                                    module_config,
                                                }));

  grpc::ServerBuilder server_builder;
  ASSERT_THAT(module_runtime->Run(server_builder), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto proxy, HardwareModuleProxy::Create(memory_namespace, config.name()));
  ASSERT_THAT(proxy.Connect(absl::Seconds(5)), IsOk());
  ASSERT_OK_AND_ASSIGN(
      auto joint_torque_cmd,
      proxy.GetMutableHardwareInterface<intrinsic_fbs::JointTorqueCommand>(
          "joint_torque_command"));

  ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  EnableMotionSync(proxy);

  // First apply a valid torque command so command_buffer_ is non-empty.
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    joint_torque_cmd->mutable_torque()->Mutate(i, 2.5);
  }
  joint_torque_cmd.UpdatedAt(Clock::Now() + Milliseconds(50));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());

  // Now send a non-finite command; ApplyCommand must clear command_buffer_
  // before returning InvalidArgumentError so the previous valid torque is not
  // re-applied by the control thread.
  joint_torque_cmd->mutable_torque()->Mutate(
      0, std::numeric_limits<double>::quiet_NaN());
  joint_torque_cmd.UpdatedAt(Clock::Now() + Milliseconds(50));
  ASSERT_THAT(proxy.ApplyCommand(absl::InfiniteFuture()), IsOk());
  const intrinsic_fbs::HardwareModuleState* hwm_state =
      proxy.GetHardwareModuleState();
  EXPECT_EQ(hwm_state->code(), intrinsic_fbs::StateCode::kFaulted);
  EXPECT_THAT(reinterpret_cast<const char*>(hwm_state->message()->Data()),
              HasSubstr("Non-finite joint torque command"));

  auto never_exit = []() { return false; };
  ::franka::Torques after_nan_torques =
      captured_callback(never_exit, state, ::franka::Duration(1));
  for (int i = 0; i < FciHwModule::kNumJoints; ++i) {
    EXPECT_THAT(after_nan_torques.tau_J[i], DoubleNear(0.0, 1e-9));
  }

  ASSERT_THAT(proxy.Deactivate(absl::InfiniteFuture()), IsOk());
}

TEST(FciHwModuleTest, ErrorCallbackPropagatesToReadStatusAndClearFaults) {
  std::string memory_namespace = UniqueMemoryNamespace();
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);

  ErrorCallback captured_error_callback;
  ::franka::RobotState state;

  auto mock_robot = std::make_unique<MockRobot>();
  MockRobot* mock_robot_ptr = mock_robot.get();
  EXPECT_CALL(*mock_robot_ptr, automaticErrorRecovery())
      .WillRepeatedly(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, setCollisionBehavior(_, _, _, _, _, _, _, _))
      .WillRepeatedly(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, readOnce()).WillRepeatedly(Return(state));
  EXPECT_CALL(*mock_robot_ptr, StartControl(_, _, _, _))
      .WillRepeatedly([&](auto, auto err_cb, bool, double) {
        captured_error_callback = std::move(err_cb);
        return absl::OkStatus();
      });
  EXPECT_CALL(*mock_robot_ptr, Stop()).WillRepeatedly(Return(absl::OkStatus()));

  auto module = std::make_unique<FciHwModule>(
      [&mock_robot](const std::string&, ::franka::RealtimeConfig)
          -> absl::StatusOr<
              std::unique_ptr<::intrinsic::franka::RobotInterface>> {
        return std::move(mock_robot);
      });

  ASSERT_OK_AND_ASSIGN(auto shm_manager, SharedMemoryManager::Create(
                                             memory_namespace, config.name()));
  ASSERT_OK_AND_ASSIGN(auto module_runtime, HardwareModuleRuntime::Create(
                                                std::move(shm_manager),
                                                {
                                                    /*realtime_clock=*/nullptr,
                                                    std::move(module),
                                                    module_config,
                                                }));

  grpc::ServerBuilder server_builder;
  ASSERT_THAT(module_runtime->Run(server_builder), IsOk());

  ASSERT_OK_AND_ASSIGN(
      auto proxy, HardwareModuleProxy::Create(memory_namespace, config.name()));
  ASSERT_THAT(proxy.Connect(absl::Seconds(5)), IsOk());

  ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  ASSERT_TRUE(captured_error_callback);

  // Trigger an error from the control thread.
  captured_error_callback(
      icon::FailedPreconditionError("Franka communication lost"));

  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kFaulted);
  EXPECT_THAT(reinterpret_cast<const char*>(
                  proxy.GetHardwareModuleState()->message()->Data()),
              HasSubstr("Franka communication lost"));

  // Deactivating and re-activating resets error state cleanly.
  ASSERT_THAT(proxy.Deactivate(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kActivated);

  // Trigger an error again and verify ClearFaults reports kAborted (causing
  // runtime to transition to kFatallyFaulted, requiring restart).
  captured_error_callback(icon::FailedPreconditionError("Franka fatal fault"));
  ASSERT_THAT(proxy.ReadStatus(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kFaulted);

  auto clear_request = proxy.ClearFaultsAsync();
  ASSERT_TRUE(clear_request.ok()) << clear_request.status().message();
  while (!clear_request.value().Ready()) {
    (void)proxy.ReadStatus(absl::InfiniteFuture());
  }
  ASSERT_THAT(clear_request.value().WaitUntil(absl::InfiniteFuture()), IsOk());
  EXPECT_EQ(proxy.GetHardwareModuleState()->code(),
            intrinsic_fbs::StateCode::kFatallyFaulted);
  EXPECT_THAT(reinterpret_cast<const char*>(
                  proxy.GetHardwareModuleState()->message()->Data()),
              HasSubstr("Franka fatal fault"));
}

TEST(FciHwModuleTest, DestructorStopsActiveRobot) {
  std::string memory_namespace = UniqueMemoryNamespace();
  intrinsic_proto::icon::HardwareModuleConfig config =
      ParseTextProtoOrDie(kValidFciConfig);
  ModuleConfig module_config(config, memory_namespace,
                             /*realtime_clock=*/nullptr);

  ::franka::RobotState state;
  auto mock_robot = std::make_unique<MockRobot>();
  MockRobot* mock_robot_ptr = mock_robot.get();
  EXPECT_CALL(*mock_robot_ptr, automaticErrorRecovery())
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, setCollisionBehavior(_, _, _, _, _, _, _, _))
      .WillOnce(Return(absl::OkStatus()));
  EXPECT_CALL(*mock_robot_ptr, readOnce()).WillOnce(Return(state));
  EXPECT_CALL(*mock_robot_ptr, StartControl(_, _, _, _))
      .WillOnce(Return(absl::OkStatus()));
  // Stop() must be invoked during teardown even without an explicit Deactivate.
  EXPECT_CALL(*mock_robot_ptr, Stop()).WillOnce(Return(absl::OkStatus()));

  {
    auto module = std::make_unique<FciHwModule>(
        [&mock_robot](const std::string&, ::franka::RealtimeConfig)
            -> absl::StatusOr<
                std::unique_ptr<::intrinsic::franka::RobotInterface>> {
          return std::move(mock_robot);
        });

    ASSERT_OK_AND_ASSIGN(
        auto shm_manager,
        SharedMemoryManager::Create(memory_namespace, config.name()));
    ASSERT_OK_AND_ASSIGN(
        auto module_runtime,
        HardwareModuleRuntime::Create(std::move(shm_manager),
                                      {
                                          /*realtime_clock=*/nullptr,
                                          std::move(module),
                                          module_config,
                                      }));

    grpc::ServerBuilder server_builder;
    ASSERT_THAT(module_runtime->Run(server_builder), IsOk());

    ASSERT_OK_AND_ASSIGN(auto proxy, HardwareModuleProxy::Create(
                                         memory_namespace, config.name()));
    ASSERT_THAT(proxy.Connect(absl::Seconds(5)), IsOk());
    ASSERT_THAT(proxy.Prepare(absl::InfiniteFuture()), IsOk());
    ASSERT_THAT(proxy.Activate(absl::InfiniteFuture()), IsOk());
  }
}

}  // namespace
}  // namespace intrinsic::fci
