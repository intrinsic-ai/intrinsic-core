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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/cc_client/operational_status.h"
#include "intrinsic/icon/cc_client/robot_config.h"
#include "intrinsic/icon/hal/proto/hardware_module_config.pb.h"
#include "intrinsic/icon/hardware_modules/kuka_rsi/kuka_rsi.pb.h"
#include "intrinsic/icon/proto/generic_part_config.pb.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/standalone/examples/standalone_icon_test_fixture.h"
#include "intrinsic/icon/utils/arm_utils.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/file_helpers.h"
#include "intrinsic/util/path_resolver/path_resolver.h"
#include "intrinsic/util/proto/get_text_proto.h"
#include "intrinsic/util/status/status_macros.h"
#include "ortools/base/file.h"

namespace intrinsic::icon {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::intrinsic::eigenmath::testing::IsApprox;
using ::testing::UnorderedElementsAre;

// Runfiles path to the composed KUKA KR6 R900-2 world `.gzf` file.
constexpr absl::string_view kWorldGzfRunfilesPath =
    "intrinsic/icon/standalone/kuka_kr6_test_world.gzf";
// Runfiles path to the KUKA RSI hardware module binary.
constexpr absl::string_view kKukaRsiHwmBinRunfilesPath =
    "intrinsic/icon/hardware_modules/kuka_rsi/kuka_rsi_hal_module_main";
// Runfiles path to the UDP KUKA RSI loopback simulator binary.
constexpr absl::string_view kKukaRsiLoopbackBinRunfilesPath =
    "intrinsic/icon/hardware_modules/kuka_rsi/kuka_rsi_loopback";
// Runfiles path to the KUKA RSI hardware module textproto config.
constexpr absl::string_view kKukaRsiHwmConfigRunfilesPath =
    "intrinsic/icon/standalone/examples/kuka_rsi_hwm_config.pbtxt";
// Runfiles path to the KUKA RSI ICON server textproto config.
constexpr absl::string_view kKukaRsiIconConfigRunfilesPath =
    "intrinsic/icon/standalone/examples/kuka_rsi_icon_config.pbtxt";
// Arm part name configured in `kuka_rsi_icon_config.pbtxt`.
constexpr absl::string_view kArmPartName = "arm";
// ADIO part name configured in `kuka_rsi_icon_config.pbtxt`.
constexpr absl::string_view kAdioPartName = "adio";
// Sensed joint position tolerance after `IsDone()` fires (rad).
constexpr double kMovePositionToleranceRad = 5.0e-3;

// Rewrites the real-robot KUKA RSI hardware module configuration to:
// * Bind `127.0.0.1:<rsi_port>` for local UDP RSI traffic (`UdpServer` and
//   `UdpClient` parse with `inet_pton(AF_INET)` and reject `localhost`).
// * Disable EKI and enable `teach_pendant_client_params` (`kuka_rsi_loopback`
//   does not serve EKI).
// * Clear `digital_output_names` (`KukaRsiLoopback` echoes an empty
//   `<DigOut/>` until after the first enabled `ApplyCommand`), while keeping
//   the 4 digital inputs and control frequency.
// * Set a 1s `rsi_timeout` and `disable_malloc_guard`.
absl::Status WritePatchedKukaRsiHwmConfig(const uint32_t rsi_port,
                                          const absl::string_view output_path) {
  intrinsic_proto::icon::HardwareModuleConfig hwm_config;
  INTR_RETURN_IF_ERROR(GetTextProto(
      PathResolver::ResolveRunfilesPathForTest(kKukaRsiHwmConfigRunfilesPath),
      hwm_config));
  intrinsic_proto::icon::KukaRsiModule rsi_config;
  if (!hwm_config.module_config().UnpackTo(&rsi_config)) {
    return absl::InternalError(
        "Failed to unpack KukaRsiModule from kuka_rsi_hwm_config.pbtxt.");
  }

  rsi_config.set_local_rsi_host("127.0.0.1");
  rsi_config.set_local_rsi_port(rsi_port);
  rsi_config.clear_eki_status_client_params();
  rsi_config.clear_eki_control_client_params();
  // Unlike a physical KRC, `KukaRsiLoopback` echoes an empty `<DigOut/>`
  // element until after the first enabled `ApplyCommand`, so clear
  // `digital_output_names` for the UDP loopback test while keeping all 4
  // `digital_input_names` active.
  rsi_config.clear_digital_output_names();
  rsi_config.mutable_teach_pendant_client_params();
  rsi_config.mutable_rsi_timeout()->set_seconds(1);

  // Still needed with `--norealtime`, which skips `SetMallocGuarded()` only on
  // the server thread while `HardwareModuleRuntime` still guards its
  // read-status and apply-command threads (and logging stays enabled).
  hwm_config.set_disable_malloc_guard(true);
  hwm_config.mutable_module_config()->PackFrom(rsi_config);
  return SetExpandedTextProto(output_path, hwm_config, file::Defaults());
}

// Launches the standalone stack with the KUKA KR6 R900-2 model, real KUKA RSI
// hardware module, and UDP `kuka_rsi_loopback` simulator.
class KukaRsiIntegrationTest : public StandaloneIconTestFixture {
 protected:
  StandaloneIconTestConfig TestConfig() const override {
    return StandaloneIconTestConfig{
        .world_gzf_runfiles_path = std::string(kWorldGzfRunfilesPath),
        .icon_config_runfiles_path =
            std::string(kKukaRsiIconConfigRunfilesPath),
    };
  }

  absl::Status StartHardwareModules(const absl::string_view shm_namespace,
                                    const absl::string_view temp_dir) override {
    const uint32_t rsi_port = tsl::net::PickUnusedPortOrDie();
    const std::string temp_hwm_config_path =
        absl::StrCat(temp_dir, "/kuka_rsi_hwm_config.pbtxt");
    INTR_RETURN_IF_ERROR(
        WritePatchedKukaRsiHwmConfig(rsi_port, temp_hwm_config_path));

    const std::vector<std::string> hwm_args = {
        absl::StrCat("--module_config_file=", temp_hwm_config_path),
        "--norealtime",
        // Skip cluster `DataLogger` connection in standalone runs.
        "--logger_connection_timeout=0s",
        absl::StrCat("--shared_memory_namespace_testonly=", shm_namespace),
    };
    // Start the HWM before `kuka_rsi_loopback` because the loopback binary is
    // the UDP client (`Connect()`/`Send()`), so the HWM must bind first and
    // LIFO teardown stops the sender before the HWM.
    INTR_RETURN_IF_ERROR(StartSubprocess(
        PathResolver::ResolveRunfilesPathForTest(kKukaRsiHwmBinRunfilesPath),
        hwm_args));

    const std::vector<std::string> loopback_args = {
        // `UdpClient` requires an IPv4 literal (`inet_pton(AF_INET)`), not
        // `localhost`.
        "--host=127.0.0.1",
        absl::StrCat("--port=", rsi_port),
        "--control_frequency=250",
        // Match the 4 `digital_input_names` in `kuka_rsi_hwm_config.pbtxt`.
        "--digital_inputs=0,0,0,0",
    };
    return StartSubprocess(PathResolver::ResolveRunfilesPathForTest(
                               kKukaRsiLoopbackBinRunfilesPath),
                           loopback_args);
  }
};

TEST_F(KukaRsiIntegrationTest, RunsRealKukaRsiHwmWithUdpLoopback) {
  ASSERT_OK_AND_ASSIGN(const Client icon_client, GetIconClient());
  EXPECT_THAT(icon_client.ListParts(),
              IsOkAndHolds(UnorderedElementsAre(kArmPartName, kAdioPartName)));

  ASSERT_OK_AND_ASSIGN(const RobotConfig robot_config, icon_client.GetConfig());
  ASSERT_OK_AND_ASSIGN(
      const intrinsic_proto::icon::GenericPartConfig arm_config,
      robot_config.GetGenericPartConfig(kArmPartName));
  EXPECT_EQ(arm_config.joint_limits_config()
                .application_limits()
                .max_position()
                .values_size(),
            6);

  EXPECT_THAT(icon_client.GetOperationalStatus(),
              IsOkAndHolds(OperationalStatus::Enabled()));

  const eigenmath::VectorXd expected_goal{{0.0, 0.0, 0.0, 0.0, 0.0, 0.15}};
  ASSERT_OK(MovePartAndWait(kArmPartName, absl::MakeConstSpan(expected_goal),
                            absl::Seconds(10)));

  ASSERT_OK_AND_ASSIGN(const intrinsic_proto::icon::PartStatus after_status,
                       icon_client.GetSinglePartStatus(kArmPartName));
  EXPECT_THAT(GetSensedJointPosition(after_status),
              IsApprox(expected_goal, kMovePositionToleranceRad))
      << absl::StrCat(after_status);
}

}  // namespace
}  // namespace intrinsic::icon
