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

#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <sys/types.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

#include "absl/flags/parse.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/types/span.h"
#include "fuzztest/fuzztest.h"
#include "fuzztest/init_fuzztest.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/matchers.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"

namespace fanuc {

namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::intrinsic::eigenmath::testing::IsApprox;
using ::testing::AllOf;
using ::testing::Field;
using ::testing::HasSubstr;

TEST(OpcuaClientUtilsTest, StringToFanucControlBoxVersion) {
  EXPECT_THAT(StringToFanucControlBoxVersion("7DF5/53"),
              IsOkAndHolds(AllOf(Field(&FanucVersion::raw_version, "7DF5/53"),
                                 Field(&FanucVersion::type,
                                       FanucControlBoxVersion::kR30iBPlus),
                                 Field(&FanucVersion::patch, 53))));
  EXPECT_THAT(StringToFanucControlBoxVersion("7DH1/25"),
              IsOkAndHolds(AllOf(
                  Field(&FanucVersion::raw_version, "7DH1/25"),
                  Field(&FanucVersion::type, FanucControlBoxVersion::kR50iA),
                  Field(&FanucVersion::patch, 25))));
  EXPECT_THAT(StringToFanucControlBoxVersion("7DF1/123"),
              IsOkAndHolds(AllOf(Field(&FanucVersion::raw_version, "7DF1/123"),
                                 Field(&FanucVersion::type,
                                       FanucControlBoxVersion::kR30iBPlus),
                                 Field(&FanucVersion::patch, 123))));

  EXPECT_THAT(StringToFanucControlBoxVersion("invalid"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid FANUC control box version string")));
  EXPECT_THAT(StringToFanucControlBoxVersion("7DX1/25"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid FANUC control box version string")));
  EXPECT_THAT(StringToFanucControlBoxVersion("7DF5/"),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Invalid FANUC control box version string")));
}

TEST(OpcuaClientUtilsTest, StringSizeTo16BitWords) {
  EXPECT_EQ(StringSizeTo16BitWordCount(0), 0);
  EXPECT_EQ(StringSizeTo16BitWordCount(1), 1);
  EXPECT_EQ(StringSizeTo16BitWordCount(2), 1);
  EXPECT_EQ(StringSizeTo16BitWordCount(3), 2);
  EXPECT_EQ(StringSizeTo16BitWordCount(10), 5);
  EXPECT_EQ(StringSizeTo16BitWordCount(std::numeric_limits<uint16_t>::max()),
            std::numeric_limits<uint16_t>::max() / 2 + 1);
}

TEST(OpcuaClientUtilsTest, ToOpcuaIndex) {
  EXPECT_EQ(ToOpcuaIndex(FanucIndex(1)), OpcuaIndex(0));
  EXPECT_EQ(ToOpcuaIndex(FanucIndex(2)), OpcuaIndex(1));
  EXPECT_EQ(ToOpcuaIndex(FanucIndex(100)), OpcuaIndex(99));
  EXPECT_EQ(ToOpcuaIndex(FanucIndex(std::numeric_limits<uint16_t>::max())),
            OpcuaIndex(std::numeric_limits<uint16_t>::max() - 1));
}

TEST(OpcuaClientUtilsTest, ToFanucIndex) {
  EXPECT_EQ(ToFanucIndex(OpcuaIndex(0)), FanucIndex(1));
  EXPECT_EQ(ToFanucIndex(OpcuaIndex(1)), FanucIndex(2));
  EXPECT_EQ(ToFanucIndex(OpcuaIndex(99)), FanucIndex(100));
  EXPECT_EQ(ToFanucIndex(OpcuaIndex(std::numeric_limits<uint16_t>::max() - 1)),
            FanucIndex(std::numeric_limits<uint16_t>::max()));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsCreate) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  EXPECT_THAT(
      mappings.GetMapping(kMaxPayloadMappingName),
      IsOkAndHolds(AllOf(Field(&SystemVariableMapping::size, 2),
                         Field(&SystemVariableMapping::var_name,
                               "$PARAM_GROUP[1].$MAX_PAYLOAD"),
                         Field(&SystemVariableMapping::multiplier, 0.0))));
  EXPECT_THAT(
      mappings.GetMapping(kPayloadMassMappingName),
      IsOkAndHolds(AllOf(
          Field(&SystemVariableMapping::size, 2),
          Field(&SystemVariableMapping::var_name, "$PLST_GRP1[1].$PAYLOAD"),
          Field(&SystemVariableMapping::multiplier, 0.0))));
  EXPECT_THAT(mappings.GetMapping(kCycleDurationMappingName),
              IsOkAndHolds(AllOf(
                  Field(&SystemVariableMapping::size, 1),
                  Field(&SystemVariableMapping::var_name, "$SCR.$ITP_TIME"),
                  Field(&SystemVariableMapping::multiplier, 1.0f))));

  EXPECT_THAT(
      mappings.GetMapping(kUserInputSignalsMappingName),
      IsOkAndHolds(AllOf(Field(&SystemVariableMapping::size, 18),
                         Field(&SystemVariableMapping::var_name, "UI[1]"),
                         Field(&SystemVariableMapping::multiplier, 1.0))));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsCreateCustomUserInput) {
  ASSERT_OK_AND_ASSIGN(auto mappings,
                       SystemVariableMappings::CreateForR30iBPlus(
                           FanucIndex(1), FanucIndex(1), "DI[1]"));
  EXPECT_THAT(mappings.GetMapping(kUserInputSignalsMappingName),
              IsOkAndHolds(Field(&SystemVariableMapping::var_name, "DI[1]")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMapping) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(36), 1, "foo", 1.0};
  ASSERT_OK_AND_ASSIGN(auto next_address, mappings.AddMapping(mapping));
  EXPECT_EQ(next_address, FanucIndex(37));
  EXPECT_THAT(mappings.GetMapping("foo"), IsOkAndHolds(mapping));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingWithCustomName) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(36), 1, "foo", 1.0};
  ASSERT_OK_AND_ASSIGN(auto next_address, mappings.AddMapping(mapping, "bar"));
  EXPECT_EQ(next_address, FanucIndex(37));
  EXPECT_THAT(mappings.GetMapping("bar"), IsOkAndHolds(mapping));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingEmptyName) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(36), 1, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping, ""),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping name must not be empty")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingEmptyVarName) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(36), 1, "", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping variable name must not be empty")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingAddressZero) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(0), 1, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping address must be > 0")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingAddressTooHigh) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(16385), 1, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping address must be <= 16384")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingSizeZero) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(1), 0, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping size must be > 0")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingSizeTooHigh) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(1), 16385, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping size must be <= 16384")));
}

TEST(OpcuaClientUtilsTest,
     SystemVariableMappingsAddMappingAddressPlusSizeTooHigh) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(16384), 2, "foo", 1.0};
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr("Mapping address + size must be <= 16385")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsAddMappingAlreadyExists) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  SystemVariableMapping mapping{FanucIndex(36), 1, "foo", 1.0};
  ASSERT_OK(mappings.AddMapping(mapping));
  EXPECT_THAT(mappings.AddMapping(mapping),
              StatusIs(absl::StatusCode::kAlreadyExists,
                       HasSubstr("Mapping 'foo' already exists")));
}

TEST(OpcuaClientUtilsTest, SystemVariableMappingsGetMappingNotFound) {
  ASSERT_OK_AND_ASSIGN(
      auto mappings,
      SystemVariableMappings::CreateForR30iBPlus(FanucIndex(1), FanucIndex(1)));
  EXPECT_THAT(mappings.GetMapping("foo"),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Mapping 'foo' not found")));
}

void Convert2Int16ToFloatRoundTrip(float expected) {
  int16_t value[3] = {1, Float32ToLowerInt16Part(expected),
                      Float32ToUpperInt16Part(expected)};
  // Use index 1 to make sure that the conversion to float works even if the
  // two int16_t entries is not properly 32bit aligned.
  const float converted = Convert2Int16ToFloat(&value[1]);
  if (!std::isnan(expected)) {
    EXPECT_EQ(converted, expected);
  } else {
    EXPECT_TRUE(std::isnan(converted));
  }
}
FUZZ_TEST(OpcuaClientUtilsTest, Convert2Int16ToFloatRoundTrip);

void Convert2Int16ToInt32RoundTrip(int32_t expected) {
  int16_t value[3] = {1, reinterpret_cast<int16_t*>(&expected)[0],
                      reinterpret_cast<int16_t*>(&expected)[1]};
  // Use index 1 to make sure that the conversion to int32_t works even if the
  // two int16_t entries are not properly 32bit aligned.
  const auto converted = Convert2Int16ToInt32(&value[1]);
  EXPECT_EQ(converted, expected);
}
FUZZ_TEST(OpcuaClientUtilsTest, Convert2Int16ToInt32RoundTrip);

void Convert2Int16ToUInt32RoundTrip(uint32_t expected) {
  int16_t value[3] = {1, reinterpret_cast<int16_t*>(&expected)[0],
                      reinterpret_cast<int16_t*>(&expected)[1]};
  // Use index 1 to make sure that the conversion to uint32_t works even if the
  // two int16_t entries are not properly 32bit aligned.
  const auto converted = Convert2Int16ToUInt32(&value[1]);
  EXPECT_EQ(converted, expected);
}
FUZZ_TEST(OpcuaClientUtilsTest, Convert2Int16ToUInt32RoundTrip);

TEST(OpcuaClientUtilsTest, Convert12Int16ToPose3d) {
  // Example taken from slide 23 in "How to access customized data with Holding
  // Registers?" in the presentation "OPC UA Server on FANUC R-30iB Plus
  // Robots".
  int16_t value[12] = {
      31417, 17418, -28427, 17594, -24569, 17543,
      // The rotations have been computed manually using the
      // same logic as they are missing in the provided example.
      0, -15564, 0, 0, 18219, 17035};
  // FANUC stores angles in degrees and distances in millimeters while we
  // internally use SI units.
  constexpr double deg_to_rad = std::numbers::pi / 180.0;
  constexpr double mm_to_m = 1.0 / 1000.0;
  constexpr double x = 553.918 * mm_to_m;
  constexpr double y = 1492.530 * mm_to_m;
  constexpr double z = 1085.001 * mm_to_m;
  intrinsic::eigenmath::Vector3d translation(x, y, z);
  constexpr double yaw = -180.0 * deg_to_rad;
  constexpr double pitch = -0.0 * deg_to_rad;
  constexpr double roll = 69.639 * deg_to_rad;
  const intrinsic::eigenmath::Quaterniond quaternion =
      Eigen::AngleAxisd(yaw, intrinsic::eigenmath::Vector3d::UnitX()) *
      Eigen::AngleAxisd(pitch, intrinsic::eigenmath::Vector3d::UnitY()) *
      Eigen::AngleAxisd(roll, intrinsic::eigenmath::Vector3d::UnitZ());
  intrinsic::Pose3d expected = intrinsic::Pose3d(quaternion, translation);
  ASSERT_OK_AND_ASSIGN(auto pose,
                       Convert12Int16ToPose3d(absl::MakeSpan(value)));
  // The values in the example are rounded to 3 decimal places, therefore we use
  // a large tolerance.
  EXPECT_THAT(pose, IsApprox(expected, 1e-5));
}

}  // namespace

}  // namespace fanuc

int main(int argc, char** argv) {
  fuzztest::ParseAbslFlags(argc, argv);
  fuzztest::InitFuzzTest(&argc, &argv);
  testing::InitGoogleMock(&argc, argv);
  absl::ParseCommandLine(argc, argv);
  return RUN_ALL_TESTS();
}
