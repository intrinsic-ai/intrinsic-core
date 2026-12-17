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

#include "intrinsic/icon/hal/lib/fieldbus/service_variable.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <type_traits>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"

namespace intrinsic::fieldbus {
namespace {

template <typename T>
class ServiceVariableTest : public ::testing::Test {
 public:
  ServiceVariableTest()
      : service_variable_(
            std::bind(&ServiceVariableTest<T>::ServiceVariableRead, this,
                      std::placeholders::_1, std::placeholders::_2),
            std::bind(&ServiceVariableTest<T>::ServiceVariableWrite, this,
                      std::placeholders::_1, std::placeholders::_2)) {}

  void SetUp() override { value_ = 42; }

  // Fake method that reads value into the buffer at data.
  // Returns an error, if size doesn't match sizeof(T).
  absl::Status ServiceVariableRead(uint8_t* data, std::size_t size) {
    if (size != sizeof(T)) {
      return absl::InvalidArgumentError(
          absl::StrCat("Size mismatch in ServiceVariableRead. Expected ",
                       sizeof(T), ", but got ", size, "."));
    }
    memcpy(data, &value_, sizeof(T));
    return absl::OkStatus();
  }

  // Fake method that writes to value from the buffer at data.
  // Returns an error, if size doesn't match sizeof(T).
  absl::Status ServiceVariableWrite(const uint8_t* data, std::size_t size) {
    if (size != sizeof(T)) {
      return absl::InvalidArgumentError(
          absl::StrCat("Size mismatch in ServiceVariableWrite. Expected ",
                       sizeof(T), ", but got ", size, "."));
    }
    memcpy(&value_, data, sizeof(T));
    return absl::OkStatus();
  }

  T value_;
  ServiceVariable service_variable_;
};

TYPED_TEST_SUITE_P(ServiceVariableTest);

TYPED_TEST_P(ServiceVariableTest, ReadWorks) {
  EXPECT_THAT(this->service_variable_.template Read<TypeParam>(),
              absl_testing::IsOkAndHolds(this->value_));
}

TYPED_TEST_P(ServiceVariableTest, WriteWorks) {
  TypeParam expected_value = 33;
  EXPECT_THAT(this->service_variable_.Write(expected_value),
              absl_testing::IsOk());
  EXPECT_EQ(this->value_, expected_value);
}

TYPED_TEST_P(ServiceVariableTest, ReadErrorIsPropagated) {
  // Make sure `InvalidType` always has a different size than `TypeParam`.
  using InvalidType =
      typename std::conditional<(sizeof(TypeParam) > sizeof(uint8_t)), uint8_t,
                                uint16_t>::type;
  EXPECT_THAT(this->service_variable_.template Read<InvalidType>(),
              absl_testing::StatusIs(absl::StatusCode::kInvalidArgument));
}
TYPED_TEST_P(ServiceVariableTest, WriteErrorIsPropagated) {
  // Make sure `InvalidType` always has a different size than `TypeParam`.
  using InvalidType =
      typename std::conditional<(sizeof(TypeParam) > sizeof(uint8_t)), uint8_t,
                                uint16_t>::type;
  InvalidType value_of_invalid_type = 33;
  EXPECT_THAT(this->service_variable_.Write(value_of_invalid_type),
              absl_testing::StatusIs(absl::StatusCode::kInvalidArgument));
}

REGISTER_TYPED_TEST_SUITE_P(ServiceVariableTest, ReadWorks, WriteWorks,
                            ReadErrorIsPropagated, WriteErrorIsPropagated);

using ServiceVariableTypes =
    ::testing::Types<int8_t, uint8_t, int16_t, uint16_t, int32_t, uint32_t,
                     int64_t, uint64_t, float, double>;
INSTANTIATE_TYPED_TEST_SUITE_P(ServiceVariableTestSuite, ServiceVariableTest,
                               ServiceVariableTypes);

TEST(ServiceVariableShortReadTest, ZeroInitializesReadBufferAcrossCalls) {
  int call_count = 0;
  ServiceVariable sv(
      [&call_count](uint8_t* data, std::size_t size) -> absl::Status {
        ++call_count;
        if (call_count == 1) {
          std::memset(data, 0xAB, size);
        } else {
          // Simulate a short upload writing only the low byte.
          data[0] = 0x12;
        }
        return absl::OkStatus();
      },
      [](const uint8_t*, std::size_t) { return absl::OkStatus(); });

  EXPECT_THAT(sv.Read<uint32_t>(), absl_testing::IsOkAndHolds(0xABABABABu));
  EXPECT_THAT(sv.Read<uint32_t>(), absl_testing::IsOkAndHolds(0x00000012u));
}

TEST(RangeCheckTest, AcceptsInRangeAndRejectsOutOfRangeSameSignedness) {
  EXPECT_THAT(RangeCheck(uint32_t{0}, std::numeric_limits<uint8_t>::min(),
                         std::numeric_limits<uint8_t>::max()),
              absl_testing::IsOk());
  EXPECT_THAT(RangeCheck(uint32_t{255}, std::numeric_limits<uint8_t>::min(),
                         std::numeric_limits<uint8_t>::max()),
              absl_testing::IsOk());
  EXPECT_THAT(RangeCheck(uint32_t{256}, std::numeric_limits<uint8_t>::min(),
                         std::numeric_limits<uint8_t>::max()),
              absl_testing::StatusIs(
                  absl::StatusCode::kOutOfRange,
                  ::testing::HasSubstr("must not be greater than 255")));

  EXPECT_THAT(RangeCheck(int32_t{-128}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::IsOk());
  EXPECT_THAT(RangeCheck(int32_t{127}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::IsOk());
  EXPECT_THAT(RangeCheck(int32_t{-129}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::StatusIs(
                  absl::StatusCode::kOutOfRange,
                  ::testing::HasSubstr("must not be less than -128")));
  EXPECT_THAT(RangeCheck(int32_t{128}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::StatusIs(
                  absl::StatusCode::kOutOfRange,
                  ::testing::HasSubstr("must not be greater than 127")));
}

TEST(RangeCheckTest, HandlesMixedSignednessAndExact64BitBounds) {
  EXPECT_THAT(
      RangeCheck(int32_t{-1}, std::numeric_limits<uint32_t>::min(),
                 std::numeric_limits<uint32_t>::max()),
      absl_testing::StatusIs(absl::StatusCode::kOutOfRange,
                             ::testing::HasSubstr("must not be less than 0")));
  EXPECT_THAT(RangeCheck(uint32_t{0}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::IsOk());
  EXPECT_THAT(RangeCheck(uint32_t{128}, std::numeric_limits<int8_t>::min(),
                         std::numeric_limits<int8_t>::max()),
              absl_testing::StatusIs(
                  absl::StatusCode::kOutOfRange,
                  ::testing::HasSubstr("must not be greater than 127")));
  EXPECT_THAT(
      RangeCheck(std::numeric_limits<uint64_t>::max(),
                 std::numeric_limits<int64_t>::min(),
                 std::numeric_limits<int64_t>::max()),
      absl_testing::StatusIs(absl::StatusCode::kOutOfRange,
                             ::testing::HasSubstr(absl::StrCat(
                                 "must not be greater than ",
                                 std::numeric_limits<int64_t>::max()))));
  EXPECT_THAT(
      RangeCheck(int64_t{-1}, std::numeric_limits<uint64_t>::min(),
                 std::numeric_limits<uint64_t>::max()),
      absl_testing::StatusIs(absl::StatusCode::kOutOfRange,
                             ::testing::HasSubstr("must not be less than 0")));
}

template <typename Source, typename Target>
concept CanRangeCheck =
    requires(Source value, Target bound) { RangeCheck(value, bound, bound); };

static_assert(CanRangeCheck<int32_t, uint8_t>);
static_assert(CanRangeCheck<uint8_t, int8_t>);
static_assert(!CanRangeCheck<double, float>);
static_assert(!CanRangeCheck<float, float>);
static_assert(!CanRangeCheck<double, int32_t>);
static_assert(!CanRangeCheck<bool, uint8_t>);
static_assert(!CanRangeCheck<char, int8_t>);
static_assert(!CanRangeCheck<int32_t, bool>);
static_assert(!CanRangeCheck<int32_t, char>);

}  // namespace
}  // namespace intrinsic::fieldbus
