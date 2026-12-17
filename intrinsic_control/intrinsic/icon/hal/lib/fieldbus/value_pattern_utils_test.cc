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

#include "intrinsic/icon/hal/lib/fieldbus/value_pattern_utils.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/icon/hal/lib/fieldbus/process_variable.h"

namespace intrinsic::fieldbus {
namespace {

using ::absl_testing::StatusIs;
using ::testing::HasSubstr;

template <typename T>
ProcessVariable CreateProcessVariable(T* value) {
  static_assert(std::is_arithmetic_v<T>);
  ProcessVariable::Type type = ProcessVariable::kUnknown;
  if constexpr (std::is_floating_point_v<T>) {
    if constexpr (sizeof(T) == 4) {
      type = ProcessVariable::kFloat;
    } else if constexpr (sizeof(T) == 8) {
      type = ProcessVariable::kDouble;
    }
  } else if constexpr (std::is_unsigned_v<T>) {
    type = ProcessVariable::kUnsignedIntegral;
  } else if constexpr (std::is_signed_v<T>) {
    type = ProcessVariable::kSignedIntegral;
  }

  constexpr std::size_t kBitSize = std::is_same_v<T, bool> ? 1 : sizeof(T) * 8;
  return ProcessVariable(reinterpret_cast<uint8_t*>(value), type, kBitSize);
}

TEST(ValidateValuePattern, FailsWhenMaskIsZero) {
  size_t num_input_bits = 32;

  EXPECT_THAT(ValidateValuePattern(/*signal_mask=*/0, /*expected_value=*/0,
                                   num_input_bits),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("mask"), HasSubstr("zero"))));
}

TEST(ValidateValuePattern, FailsWhenMaskIsTooLarge) {
  size_t num_input_bits = 8;

  EXPECT_THAT(ValidateValuePattern(/*signal_mask=*/0x100, /*expected_value=*/0,
                                   num_input_bits),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("signal_mask"),
                             HasSubstr("outside of the valid range"),
                             HasSubstr("[0,7]"))));
}

TEST(ValidateValuePattern, FailsWhenExpectedValueIsTooLarge) {
  size_t num_input_bits = 8;

  EXPECT_THAT(ValidateValuePattern(/*signal_mask=*/0x1,
                                   /*expected_value=*/0x100, num_input_bits),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("expected_value"),
                             HasSubstr("outside of the valid range"),
                             HasSubstr("[0,7]"))));
}

TEST(ValidateValuePattern, WorksFor1Bit) {
  size_t num_input_bits = 1;

  EXPECT_OK(ValidateValuePattern(/*signal_mask=*/0x1, /*expected_value=*/0x1,
                                 num_input_bits));
}

TEST(ValidateValuePattern, Works) {
  size_t num_input_bits = 8;

  EXPECT_OK(ValidateValuePattern(/*signal_mask=*/0x1, /*expected_value=*/0x1,
                                 num_input_bits));
}

TEST(ValidateValuePattern, WorksFor32BitVariable) {
  size_t num_input_bits = 32;

  EXPECT_OK(ValidateValuePattern(/*signal_mask=*/0x4, /*expected_value=*/0x4,
                                 num_input_bits));
}

TEST(ValidateValuePattern, FailsFor64BitVariable) {
  size_t num_input_bits = 64;

  EXPECT_THAT(ValidateValuePattern(/*signal_mask=*/0x4, /*expected_value=*/0x4,
                                   num_input_bits),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       AllOf(HasSubstr("32"), HasSubstr("64"))));
}

TEST(ValidateValuePatternProcessVariable,
     FailsWithActionableMessageWhenMaskIsZero) {
  uint8_t value = 0;
  auto var = CreateProcessVariable(&value);

  EXPECT_THAT(
      ValidateValuePattern(/*signal_mask=*/0, /*expected_value=*/0, var),
      StatusIs(absl::StatusCode::kInvalidArgument,
               AllOf(HasSubstr("mask"), HasSubstr("zero"),
                     HasSubstr("BEHAVIOR_IGNORE_ALWAYS"))));
}

TEST(ValidateValuePatternProcessVariable, FailsWhenMaskIsTooLarge) {
  uint8_t value = 0;
  auto var = CreateProcessVariable(&value);

  EXPECT_THAT(
      ValidateValuePattern(/*signal_mask=*/0x100, /*expected_value=*/0, var),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          AllOf(HasSubstr("signal_mask"),
                HasSubstr("outside of the valid range"), HasSubstr("[0,7]"))));
}

TEST(ValidateValuePatternProcessVariable, FailsWhenExpectedValueIsTooLarge) {
  uint8_t value = 0;
  auto var = CreateProcessVariable(&value);

  EXPECT_THAT(
      ValidateValuePattern(/*signal_mask=*/0x1, /*expected_value=*/0x100, var),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          AllOf(HasSubstr("expected_value"),
                HasSubstr("outside of the valid range"), HasSubstr("[0,7]"))));
}

TEST(ValidateValuePatternProcessVariable, Works) {
  uint8_t value = 0;
  auto var = CreateProcessVariable(&value);

  EXPECT_OK(
      ValidateValuePattern(/*signal_mask=*/0x1, /*expected_value=*/0x1, var));
}

TEST(ValidateValuePatternProcessVariable, WorksFor32BitVariable) {
  uint32_t value = 0;
  auto var = CreateProcessVariable(&value);

  EXPECT_OK(
      ValidateValuePattern(/*signal_mask=*/0x4, /*expected_value=*/0x4, var));
}

}  // namespace
}  // namespace intrinsic::fieldbus
