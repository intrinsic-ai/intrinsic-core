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

#include "intrinsic/icon/hal/lib/fieldbus/fake_variable_registry.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/string_view.h"
#include "internal/testing.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"

namespace intrinsic::fieldbus {
namespace {

template <typename T>
class FakeVariableRegistryTest : public ::testing::Test {
 public:
  static constexpr absl::string_view kInputVariableName = "input";
  static constexpr absl::string_view kWrongInputVariableName = "wrong_input";
  static constexpr absl::string_view kOutputVariableName = "output";
  static constexpr absl::string_view kWrongOutputVariableName = "wrong_output";
  static constexpr uint32_t kServiceVariableIndex = 10;
  static constexpr uint32_t kWrongServiceVariableIndex = 20;
  static constexpr uint32_t kServiceVariableSubindex = 11;
  static constexpr uint32_t kWrongServiceVariableSubindex = 21;
  static constexpr int32_t kServiceVariableBusPosition = 12;
  static constexpr int32_t kWrongServiceVariableBusPosition = 22;
  static constexpr uint64_t kArrayIndex = 2;
  static constexpr uint64_t kWrongArrayIndex = 3;
  static constexpr uint64_t kArraySize = 3;

  void SetUp() override {
    input_value_ = 42;
    output_value_ = 43;
    service_variable_value_ = 44;
    std::fill_n(input_array_value_, kArraySize, 45);
    std::fill_n(output_array_value_, kArraySize, 46);
  }

  FakeVariableRegistry registry_;
  T input_value_;
  T output_value_;
  T service_variable_value_;
  T input_array_value_[kArraySize];
  T output_array_value_[kArraySize];
  uint64_t asan_mem_buffer_;
};

TYPED_TEST_SUITE_P(FakeVariableRegistryTest);

TYPED_TEST_P(FakeVariableRegistryTest, AddAndReadOfInputVariableWorks) {
  this->registry_.AddInputProcessVariable(this->kInputVariableName,
                                          &this->input_value_);
  ASSERT_OK_AND_ASSIGN(
      auto input_bus_variable,
      this->registry_.GetInputVariable(this->kInputVariableName));

  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      TypeParam value, input_bus_variable.template Read<TypeParam>());
  EXPECT_EQ(value, this->input_value_);
}

TYPED_TEST_P(FakeVariableRegistryTest,
             AddAndReadOfInputArrayFieldVariableWorks) {
  this->registry_.AddInputProcessVariableArray(
      this->kInputVariableName, std::begin(this->input_array_value_),
      std::end(this->input_array_value_));
  ASSERT_OK_AND_ASSIGN(auto input_bus_variable,
                       this->registry_.GetInputArrayFieldVariable(
                           this->kInputVariableName,
                           FakeVariableRegistryTest<TypeParam>::kArrayIndex));
  // Check out of bounds.
  EXPECT_THAT(this->registry_.GetInputArrayFieldVariable(
                  this->kInputVariableName,
                  FakeVariableRegistryTest<TypeParam>::kWrongArrayIndex),
              absl_testing::StatusIs(absl::StatusCode::kOutOfRange));

  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(
      TypeParam value, input_bus_variable.template Read<TypeParam>());
  TypeParam expected_value =
      this->input_array_value_
          [FakeVariableRegistryTest<TypeParam>::kArrayIndex];
  EXPECT_EQ(value, expected_value);
}

TYPED_TEST_P(FakeVariableRegistryTest, AddAndWriteOfOutputVariableWorks) {
  this->registry_.AddOutputProcessVariable(this->kOutputVariableName,
                                           &this->output_value_);
  ASSERT_OK_AND_ASSIGN(
      auto output_bus_variable,
      this->registry_.GetOutputVariable(this->kOutputVariableName));

  EXPECT_NE(this->output_value_, 0);
  TypeParam zero = 0;
  EXPECT_OK(output_bus_variable.Write(zero));

  EXPECT_EQ(this->output_value_, 0);
}

TYPED_TEST_P(FakeVariableRegistryTest,
             AddAndReadOfOutputArrayFieldVariableWorks) {
  this->registry_.AddOutputProcessVariableArray(
      this->kOutputVariableName, std::begin(this->output_array_value_),
      std::end(this->output_array_value_));
  ASSERT_OK_AND_ASSIGN(auto output_bus_variable,
                       this->registry_.GetOutputArrayFieldVariable(
                           this->kOutputVariableName,
                           FakeVariableRegistryTest<TypeParam>::kArrayIndex));
  // Check out of bounds.
  EXPECT_THAT(this->registry_.GetOutputArrayFieldVariable(
                  this->kOutputVariableName,
                  FakeVariableRegistryTest<TypeParam>::kWrongArrayIndex),
              absl_testing::StatusIs(absl::StatusCode::kOutOfRange));

  EXPECT_NE(this->output_array_value_
                [FakeVariableRegistryTest<TypeParam>::kArrayIndex],
            0);
  TypeParam zero = 0;
  EXPECT_OK(output_bus_variable.Write(zero));

  EXPECT_EQ(this->output_array_value_
                [FakeVariableRegistryTest<TypeParam>::kArrayIndex],
            0);
}

TYPED_TEST_P(FakeVariableRegistryTest, AddAndReadWriteOfServiceVariableWorks) {
  this->registry_.AddServiceVariable(
      this->kServiceVariableIndex, this->kServiceVariableSubindex,
      this->kServiceVariableBusPosition, &this->service_variable_value_);
  ASSERT_OK_AND_ASSIGN(
      auto service_variable,
      this->registry_.GetServiceVariable(this->kServiceVariableIndex,
                                         this->kServiceVariableSubindex,
                                         this->kServiceVariableBusPosition));

  // Read
  ASSERT_OK_AND_ASSIGN(TypeParam value,
                       service_variable.template Read<TypeParam>());
  EXPECT_EQ(value, this->service_variable_value_);

  // Write
  TypeParam zero = 0;
  EXPECT_OK(service_variable.Write(zero));
  EXPECT_EQ(this->service_variable_value_, 0);
}

TYPED_TEST_P(FakeVariableRegistryTest, GetInputVariableFailsWithUnknownName) {
  this->registry_.AddInputProcessVariable(this->kInputVariableName,
                                          &this->input_value_);

  EXPECT_THAT(this->registry_.GetInputVariable(this->kWrongInputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetInputArrayFieldVariableFailsWithUnknownName) {
  this->registry_.AddInputProcessVariableArray(
      this->kInputVariableName, std::begin(this->input_array_value_),
      std::end(this->input_array_value_));

  EXPECT_THAT(this->registry_.GetInputArrayFieldVariable(
                  this->kWrongInputVariableName,
                  FakeVariableRegistryTest<TypeParam>::kArrayIndex),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest, GetOutputVariableFailsWithUnknownName) {
  this->registry_.AddOutputProcessVariable(this->kOutputVariableName,
                                           &this->output_value_);

  EXPECT_THAT(this->registry_.GetOutputVariable(this->kWrongOutputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetOutputArrayFieldVariableFailsWithUnknownName) {
  this->registry_.AddOutputProcessVariableArray(
      this->kOutputVariableName, std::begin(this->output_array_value_),
      std::end(this->output_array_value_));

  EXPECT_THAT(this->registry_.GetOutputArrayFieldVariable(
                  this->kWrongOutputVariableName,
                  FakeVariableRegistryTest<TypeParam>::kArrayIndex),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetOutputVariableFailsToGetInputVariable) {
  this->registry_.AddInputProcessVariable(this->kInputVariableName,
                                          &this->input_value_);

  EXPECT_THAT(this->registry_.GetOutputVariable(this->kInputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetInputVariableFailsToGetOutputVariable) {
  this->registry_.AddOutputProcessVariable(this->kOutputVariableName,
                                           &this->output_value_);

  EXPECT_THAT(this->registry_.GetInputVariable(this->kOutputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetInputVariableFailsToGetInputArrayFieldVariable) {
  this->registry_.AddInputProcessVariableArray(
      this->kInputVariableName, std::begin(this->input_array_value_),
      std::end(this->input_array_value_));

  EXPECT_THAT(this->registry_.GetInputVariable(this->kInputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetOutputVariableFailsToGetOutputArrayFieldVariable) {
  this->registry_.AddOutputProcessVariableArray(
      this->kOutputVariableName, std::begin(this->output_array_value_),
      std::end(this->output_array_value_));

  EXPECT_THAT(this->registry_.GetOutputVariable(this->kOutputVariableName),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

TYPED_TEST_P(FakeVariableRegistryTest,
             GetServiceVariableFailsWithUnknownIndices) {
  this->registry_.AddServiceVariable(
      this->kServiceVariableIndex, this->kServiceVariableSubindex,
      this->kServiceVariableBusPosition, &this->service_variable_value_);
  // Wrong index.
  EXPECT_THAT(
      this->registry_.GetServiceVariable(this->kWrongServiceVariableIndex,
                                         this->kServiceVariableSubindex,
                                         this->kServiceVariableBusPosition),
      absl_testing::StatusIs(absl::StatusCode::kNotFound));
  // Wrong subindex.
  EXPECT_THAT(
      this->registry_.GetServiceVariable(this->kServiceVariableIndex,
                                         this->kWrongServiceVariableSubindex,
                                         this->kServiceVariableBusPosition),
      absl_testing::StatusIs(absl::StatusCode::kNotFound));
  // Wrong bus_position.
  EXPECT_THAT(this->registry_.GetServiceVariable(
                  this->kServiceVariableIndex, this->kServiceVariableSubindex,
                  this->kWrongServiceVariableBusPosition),
              absl_testing::StatusIs(absl::StatusCode::kNotFound));
}

REGISTER_TYPED_TEST_SUITE_P(FakeVariableRegistryTest,
                            AddAndReadOfInputVariableWorks,
                            AddAndReadOfInputArrayFieldVariableWorks,
                            AddAndWriteOfOutputVariableWorks,
                            AddAndReadOfOutputArrayFieldVariableWorks,
                            AddAndReadWriteOfServiceVariableWorks,
                            GetInputVariableFailsWithUnknownName,
                            GetInputArrayFieldVariableFailsWithUnknownName,
                            GetOutputVariableFailsWithUnknownName,
                            GetOutputArrayFieldVariableFailsWithUnknownName,
                            GetOutputVariableFailsToGetInputVariable,
                            GetInputVariableFailsToGetOutputVariable,
                            GetInputVariableFailsToGetInputArrayFieldVariable,
                            GetOutputVariableFailsToGetOutputArrayFieldVariable,
                            GetServiceVariableFailsWithUnknownIndices);
using TestingTypes =
    ::testing::Types<int8_t, uint8_t, int16_t, uint16_t, int32_t, uint32_t,
                     int64_t, uint64_t, float, double, bool>;
using TestingTypesX = ::testing::Types<int8_t>;
INSTANTIATE_TYPED_TEST_SUITE_P(FakeVariableRegistryTestSuite,
                               FakeVariableRegistryTest, TestingTypes);

}  // namespace
}  // namespace intrinsic::fieldbus
