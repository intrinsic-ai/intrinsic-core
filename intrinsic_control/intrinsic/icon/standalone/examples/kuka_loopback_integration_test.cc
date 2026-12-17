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

#include <string>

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
#include "intrinsic/icon/proto/generic_part_config.pb.h"
#include "intrinsic/icon/proto/part_status.pb.h"
#include "intrinsic/icon/standalone/examples/standalone_icon_test_fixture.h"
#include "intrinsic/icon/utils/arm_utils.h"
#include "intrinsic/util/path_resolver/path_resolver.h"

namespace intrinsic::icon {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::intrinsic::eigenmath::testing::IsApprox;
using ::testing::ElementsAre;

// Runfiles path to the composed KUKA KR6 R900-2 world `.gzf` file.
constexpr absl::string_view kWorldGzfRunfilesPath =
    "intrinsic/icon/standalone/kuka_kr6_test_world.gzf";
// Runfiles path to the loopback hardware module binary.
constexpr absl::string_view kLoopbackHwmBinRunfilesPath =
    "intrinsic/icon/hardware_modules/loopback/loopback_hardware_module_main";
// Runfiles path to the loopback hardware module textproto config.
constexpr absl::string_view kLoopbackHwmConfigRunfilesPath =
    "intrinsic/icon/standalone/examples/kuka_loopback_hwm_config.pbtxt";
// Runfiles path to the loopback ICON server textproto config.
constexpr absl::string_view kIconConfigRunfilesPath =
    "intrinsic/icon/standalone/examples/kuka_loopback_icon_config.pbtxt";
// Part name configured in `kuka_loopback_icon_config.pbtxt`.
constexpr absl::string_view kArmPartName = "arm";
// Sensed joint position tolerance at startup (rad).
constexpr double kInitialPositionToleranceRad = 1.0e-4;
// Sensed joint position tolerance after `IsDone()` fires (rad).
constexpr double kMovePositionToleranceRad = 5.0e-3;

// Launches the standalone stack with the KUKA KR6 R900-2 model and the generic
// loopback hardware module.
class KukaLoopbackIntegrationTest : public StandaloneIconTestFixture {
 protected:
  StandaloneIconTestConfig TestConfig() const override {
    return StandaloneIconTestConfig{
        .world_gzf_runfiles_path = std::string(kWorldGzfRunfilesPath),
        .icon_config_runfiles_path = std::string(kIconConfigRunfilesPath),
    };
  }

  absl::Status StartHardwareModules(
      const absl::string_view shm_namespace,
      const absl::string_view /*temp_dir*/) override {
    return StartSubprocess(
        PathResolver::ResolveRunfilesPathForTest(kLoopbackHwmBinRunfilesPath),
        {
            absl::StrCat("--module_config_file=",
                         PathResolver::ResolveRunfilesPathForTest(
                             kLoopbackHwmConfigRunfilesPath)),
            "--norealtime",
            // Skip cluster `DataLogger` connection in standalone runs.
            "--logger_connection_timeout=0s",
            absl::StrCat("--shared_memory_namespace_testonly=", shm_namespace),
        });
  }
};

TEST_F(KukaLoopbackIntegrationTest, RunsWithWorldAdapterAndLoopbackHwm) {
  ASSERT_OK_AND_ASSIGN(const Client icon_client, GetIconClient());
  ASSERT_OK_AND_ASSIGN(const RobotConfig robot_config, icon_client.GetConfig());
  ASSERT_OK_AND_ASSIGN(
      const intrinsic_proto::icon::GenericPartConfig arm_config,
      robot_config.GetGenericPartConfig(kArmPartName));
  EXPECT_EQ(arm_config.joint_limits_config()
                .application_limits()
                .max_position()
                .values_size(),
            6);

  EXPECT_THAT(icon_client.ListParts(), IsOkAndHolds(ElementsAre(kArmPartName)));
  EXPECT_THAT(icon_client.GetOperationalStatus(),
              IsOkAndHolds(OperationalStatus::Enabled()));

  ASSERT_OK_AND_ASSIGN(const intrinsic_proto::icon::PartStatus before_status,
                       icon_client.GetSinglePartStatus(kArmPartName));
  EXPECT_THAT(
      GetSensedJointPosition(before_status),
      IsApprox(eigenmath::VectorXd::Zero(6), kInitialPositionToleranceRad));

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
