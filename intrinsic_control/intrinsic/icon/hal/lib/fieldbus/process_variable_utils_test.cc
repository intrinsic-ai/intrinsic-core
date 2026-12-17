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

#include "intrinsic/icon/hal/lib/fieldbus/process_variable_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

#include "absl/status/status.h"
#include "intrinsic/icon/hal/lib/fieldbus/fake_variable_registry.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"

namespace intrinsic::fieldbus {
namespace {

using ::intrinsic::icon::RealtimeIsOkAndHolds;
using ::intrinsic::icon::RealtimeStatusIs;

class ProcessVariableUtilsTest : public ::testing::Test {
 protected:
  ProcessVariableUtilsTest() {
    registry_.AddInputProcessVariable("bool_variable", &bool_variable_);
    registry_.AddInputProcessVariable("uint8_variable", &uint8_variable_);
    registry_.AddInputProcessVariable("uint16_variable", &uint16_variable_);
    registry_.AddInputProcessVariable("uint32_variable", &uint32_variable_);
    registry_.AddInputProcessVariable("uint64_variable", &uint64_variable_);
    registry_.AddInputProcessVariable("int8_variable", &int8_variable_);
    registry_.AddInputProcessVariable("int16_variable", &int16_variable_);
    registry_.AddInputProcessVariable("int32_variable", &int32_variable_);
    registry_.AddInputProcessVariable("int64_variable", &int64_variable_);
    registry_.AddInputProcessVariable("float_variable", &float_variable_);
    registry_.AddInputProcessVariable("double_variable", &double_variable_);
  }

  void SetVariablesToMax() {
    bool_variable_ = true;
    uint8_variable_ = std::numeric_limits<uint8_t>::max();
    uint16_variable_ = std::numeric_limits<uint16_t>::max();
    uint32_variable_ = std::numeric_limits<uint32_t>::max();
    uint64_variable_ = std::numeric_limits<uint64_t>::max();
    int8_variable_ = std::numeric_limits<int8_t>::max();
    int16_variable_ = std::numeric_limits<int16_t>::max();
    int32_variable_ = std::numeric_limits<int32_t>::max();
    int64_variable_ = std::numeric_limits<int64_t>::max();
    float_variable_ = std::numeric_limits<float>::max();
    double_variable_ = std::numeric_limits<double>::max();
  }

  void SetVariablesToMin() {
    bool_variable_ = true;
    uint8_variable_ = std::numeric_limits<uint8_t>::min();
    uint16_variable_ = std::numeric_limits<uint16_t>::min();
    uint32_variable_ = std::numeric_limits<uint32_t>::min();
    uint64_variable_ = std::numeric_limits<uint64_t>::min();
    int8_variable_ = std::numeric_limits<int8_t>::min();
    int16_variable_ = std::numeric_limits<int16_t>::min();
    int32_variable_ = std::numeric_limits<int32_t>::min();
    int64_variable_ = std::numeric_limits<int64_t>::min();
    float_variable_ = std::numeric_limits<float>::min();
    double_variable_ = std::numeric_limits<double>::min();
  }

  void SetVariablesToLowest() {
    bool_variable_ = true;
    uint8_variable_ = std::numeric_limits<uint8_t>::lowest();
    uint16_variable_ = std::numeric_limits<uint16_t>::lowest();
    uint32_variable_ = std::numeric_limits<uint32_t>::lowest();
    uint64_variable_ = std::numeric_limits<uint64_t>::lowest();
    int8_variable_ = std::numeric_limits<int8_t>::lowest();
    int16_variable_ = std::numeric_limits<int16_t>::lowest();
    int32_variable_ = std::numeric_limits<int32_t>::lowest();
    int64_variable_ = std::numeric_limits<int64_t>::lowest();
    float_variable_ = std::numeric_limits<float>::lowest();
    double_variable_ = std::numeric_limits<double>::lowest();
  }

  void SetVariablesToZero() {
    bool_variable_ = false;
    uint8_variable_ = 0;
    uint16_variable_ = 0;
    uint32_variable_ = 0;
    uint64_variable_ = 0;
    int8_variable_ = 0;
    int16_variable_ = 0;
    int32_variable_ = 0;
    int64_variable_ = 0;
    float_variable_ = 0;
    double_variable_ = 0;
  }

 protected:
  bool bool_variable_ = true;
  uint8_t uint8_variable_ = std::numeric_limits<uint8_t>::max();
  uint16_t uint16_variable_ = std::numeric_limits<uint16_t>::max();
  uint32_t uint32_variable_ = std::numeric_limits<uint32_t>::max();
  uint64_t uint64_variable_ = std::numeric_limits<uint64_t>::max();
  int8_t int8_variable_ = std::numeric_limits<int8_t>::max();
  int16_t int16_variable_ = std::numeric_limits<int16_t>::max();
  int32_t int32_variable_ = std::numeric_limits<int32_t>::max();
  int64_t int64_variable_ = std::numeric_limits<int64_t>::max();
  float float_variable_ = std::numeric_limits<float>::max();
  double double_variable_ = std::numeric_limits<double>::max();
  FakeVariableRegistry registry_;
};

TEST_F(ProcessVariableUtilsTest, ReadAsDoubleWhenMax) {
  SetVariablesToMax();
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(double_variable_));
}

TEST_F(ProcessVariableUtilsTest, ReadAsDoubleWhenLowest) {
  SetVariablesToLowest();
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(double_variable_));
}
TEST_F(ProcessVariableUtilsTest, ReadAsDoubleWhenMin) {
  SetVariablesToMin();
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(double_variable_));
}

TEST_F(ProcessVariableUtilsTest, ReadAsDoubleWhenZero) {
  SetVariablesToZero();
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(false));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<double>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(0));
}

TEST_F(ProcessVariableUtilsTest, ReadAsFloatWhenMax) {
  SetVariablesToMax();
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("double_variable").value()),
      RealtimeStatusIs(absl::StatusCode::kOutOfRange));
}

TEST_F(ProcessVariableUtilsTest, ReadAsFloatWhenLowest) {
  SetVariablesToLowest();
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("double_variable").value()),
      RealtimeStatusIs(absl::StatusCode::kOutOfRange));
}

TEST_F(ProcessVariableUtilsTest, ReadAsFloatWhenMin) {
  SetVariablesToMin();
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(bool_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(uint8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(uint16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(uint32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(uint64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(int8_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(int16_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(int32_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(int64_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(float_variable_));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(double_variable_));
}

TEST_F(ProcessVariableUtilsTest, ReadAsFloatWhenZero) {
  SetVariablesToZero();
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("bool_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint8_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint16_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint32_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("uint64_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int8_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int16_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int32_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("int64_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("float_variable").value()),
      RealtimeIsOkAndHolds(0));
  EXPECT_THAT(
      ReadAs<float>(registry_.GetInputVariable("double_variable").value()),
      RealtimeIsOkAndHolds(0));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeDoubleToUint64) {
  EXPECT_FALSE((IsOutOfRange<double, uint64_t>(0.0)));
  EXPECT_FALSE((IsOutOfRange<double, uint64_t>(100.0)));
  EXPECT_FALSE((IsOutOfRange<double, uint64_t>(
      static_cast<double>(std::numeric_limits<uint64_t>::max() - 1000000))));
  EXPECT_TRUE((IsOutOfRange<double, uint64_t>(-1.0)));
  EXPECT_TRUE(
      (IsOutOfRange<double, uint64_t>(std::numeric_limits<double>::max())));
  // 2^64 is out of range for uint64_t
  EXPECT_TRUE((IsOutOfRange<double, uint64_t>(18446744073709551616.0)));
  // 2^64 - 2048 is representable and fits
  EXPECT_FALSE((IsOutOfRange<double, uint64_t>(18446744073709549568.0)));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeDoubleToInt64) {
  EXPECT_FALSE((IsOutOfRange<double, int64_t>(0.0)));
  EXPECT_FALSE((IsOutOfRange<double, int64_t>(-100.0)));
  EXPECT_FALSE((IsOutOfRange<double, int64_t>(100.0)));
  EXPECT_TRUE(
      (IsOutOfRange<double, int64_t>(std::numeric_limits<double>::lowest())));
  EXPECT_TRUE(
      (IsOutOfRange<double, int64_t>(std::numeric_limits<double>::max())));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeFloatToUint8) {
  EXPECT_FALSE((IsOutOfRange<float, uint8_t>(0.0f)));
  EXPECT_FALSE((IsOutOfRange<float, uint8_t>(255.0f)));
  EXPECT_TRUE((IsOutOfRange<float, uint8_t>(-1.0f)));
  EXPECT_TRUE((IsOutOfRange<float, uint8_t>(256.0f)));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeFloatToUint8Lax) {
  // With check_fractional_loss = false, fractional values that truncate to
  // valid range are allowed.
  EXPECT_FALSE(
      (IsOutOfRange<float, uint8_t>(100.5f, /*check_fractional_loss=*/false)));
  EXPECT_FALSE(
      (IsOutOfRange<float, uint8_t>(0.5f, /*check_fractional_loss=*/false)));
  EXPECT_FALSE(
      (IsOutOfRange<float, uint8_t>(254.9f, /*check_fractional_loss=*/false)));

  // Out of range boundaries are still enforced.
  EXPECT_TRUE(
      (IsOutOfRange<float, uint8_t>(-1.0f, /*check_fractional_loss=*/false)));
  EXPECT_TRUE(
      (IsOutOfRange<float, uint8_t>(256.0f, /*check_fractional_loss=*/false)));

  // With check_fractional_loss = true (default), fractional values are
  // rejected.
  EXPECT_TRUE((IsOutOfRange<float, uint8_t>(100.5f)));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeDoubleToInt64Lax) {
  // With check_fractional_loss = false, fractional values that truncate to
  // valid range are allowed.
  EXPECT_FALSE(
      (IsOutOfRange<double, int64_t>(100.5, /*check_fractional_loss=*/false)));
  EXPECT_FALSE(
      (IsOutOfRange<double, int64_t>(-100.5, /*check_fractional_loss=*/false)));

  // Out of range boundaries are still enforced.
  EXPECT_TRUE((IsOutOfRange<double, int64_t>(std::numeric_limits<double>::max(),
                                             /*check_fractional_loss=*/false)));
  EXPECT_TRUE((IsOutOfRange<double, int64_t>(
      std::numeric_limits<double>::lowest(), /*check_fractional_loss=*/false)));

  // With check_fractional_loss = true (default), fractional values are
  // rejected.
  EXPECT_TRUE((IsOutOfRange<double, int64_t>(100.5)));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeDoubleToFloat) {
  EXPECT_FALSE((IsOutOfRange<double, float>(0.0)));
  EXPECT_FALSE((IsOutOfRange<double, float>(1.0)));
  EXPECT_FALSE((IsOutOfRange<double, float>(-1.0)));
  // Use actual float limits to avoid precision issues in literal representation
  EXPECT_FALSE(
      (IsOutOfRange<double, float>(std::numeric_limits<float>::max())));
  EXPECT_FALSE(
      (IsOutOfRange<double, float>(std::numeric_limits<float>::lowest())));

  // Out of range
  EXPECT_TRUE((IsOutOfRange<double, float>(1e40)));
  EXPECT_TRUE((IsOutOfRange<double, float>(-1e40)));
  EXPECT_TRUE(
      (IsOutOfRange<double, float>(std::numeric_limits<double>::max())));
  EXPECT_TRUE(
      (IsOutOfRange<double, float>(std::numeric_limits<double>::lowest())));

  // Special values
  EXPECT_TRUE(
      (IsOutOfRange<double, float>(std::numeric_limits<double>::quiet_NaN())));
  EXPECT_TRUE(
      (IsOutOfRange<double, float>(std::numeric_limits<double>::infinity())));
  EXPECT_TRUE(
      (IsOutOfRange<double, float>(-std::numeric_limits<double>::infinity())));
}

TEST_F(ProcessVariableUtilsTest, IsOutOfRangeFloatToDouble) {
  EXPECT_FALSE((IsOutOfRange<float, double>(0.0f)));
  EXPECT_FALSE((IsOutOfRange<float, double>(1.0f)));
  EXPECT_FALSE((IsOutOfRange<float, double>(-1.0f)));
  EXPECT_FALSE(
      (IsOutOfRange<float, double>(std::numeric_limits<float>::max())));
  EXPECT_FALSE(
      (IsOutOfRange<float, double>(std::numeric_limits<float>::lowest())));

  // Special values
  EXPECT_TRUE(
      (IsOutOfRange<float, double>(std::numeric_limits<float>::quiet_NaN())));
  EXPECT_TRUE(
      (IsOutOfRange<float, double>(std::numeric_limits<float>::infinity())));
  EXPECT_TRUE(
      (IsOutOfRange<float, double>(-std::numeric_limits<float>::infinity())));
}

}  // namespace

}  // namespace intrinsic::fieldbus
