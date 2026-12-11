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

#include "intrinsic/icon/hal/lib/adio/adio_bus_component.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "internal/testing.h"
#include "intrinsic/icon/hal/default_hardware_interfaces.h"  // IWYU pragma: keep
#include "intrinsic/icon/hal/hardware_interface_registry.h"
#include "intrinsic/icon/hal/interfaces/io_controller.fbs.h"
#include "intrinsic/icon/hal/lib/adio/v1/adio_bus_component_config.pb.h"
#include "intrinsic/icon/hal/lib/fieldbus/async_device_request.h"
#include "intrinsic/icon/hal/lib/fieldbus/device_init_context.h"
#include "intrinsic/icon/hal/lib/fieldbus/fake_variable_registry.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/shared_memory_manager.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/util/proto/parse_text_proto.h"

namespace intrinsic::adio {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic::fieldbus::RequestStatus;
using ::intrinsic::fieldbus::RequestType;
using ::intrinsic::icon::RealtimeIsOkAndHolds;
using ::intrinsic::icon::RealtimeStatusIs;
using ::testing::AllOf;
using ::testing::HasSubstr;

const absl::string_view kModuleName = "some_module";

template <typename T>
class AdioFakeVariableRegistry : public fieldbus::FakeVariableRegistry {
 public:
  static constexpr uint64_t kArraySize = 3;

  AdioFakeVariableRegistry() : fieldbus::FakeVariableRegistry(), variable_(0) {
    AddInputProcessVariable("input", &variable_);
    AddOutputProcessVariable("output", &variable_);
    AddInputProcessVariableArray("input_array", std::begin(array_variable_),
                                 std::end(array_variable_));
    AddOutputProcessVariableArray("output_array", std::begin(array_variable_),
                                  std::end(array_variable_));
  }

  void SetValue(T value) { variable_ = value; }
  T GetValue() { return variable_; }

 private:
  T variable_;
  T array_variable_[kArraySize];
};

template <typename T>
class AdioBusComponentTest : public ::testing::Test {
 public:
  AdioBusComponentTest() : registry_(AdioFakeVariableRegistry<T>()) {}

  void SetUp() override {
    ASSERT_OK_AND_ASSIGN(
        shm_manager_,
        intrinsic::icon::SharedMemoryManager::Create(
            intrinsic::icon::UniqueMemoryNamespace(), kModuleName));
    hardware_interface_registry_ =
        intrinsic::icon::HardwareInterfaceRegistry(*shm_manager_);
  }

  intrinsic::icon::HardwareInterfaceRegistry& GetHardwareInterfaceRegistry() {
    QCHECK(hardware_interface_registry_.has_value());
    return *hardware_interface_registry_;
  }

  fieldbus::DeviceInitContext GetDeviceInitContext() {
    QCHECK(hardware_interface_registry_.has_value());
    return fieldbus::DeviceInitContext(*hardware_interface_registry_,
                                       registry_);
  }

 protected:
  AdioFakeVariableRegistry<T> registry_;
  std::unique_ptr<intrinsic::icon::SharedMemoryManager> shm_manager_;
  std::optional<intrinsic::icon::HardwareInterfaceRegistry>
      hardware_interface_registry_;
};

constexpr absl::string_view kNamedDigitalInput = R"pb(
  interface_name: "adio_interface"
  digital_input_variable: { variable_name: "input" }
)pb";

constexpr absl::string_view kNamedDigitalInputArrayField = R"pb(
  interface_name: "adio_interface"
  digital_input_variable: { variable_name: "input_array" array_index: 1 }
)pb";

constexpr absl::string_view kNamedDigitalInputArrayFieldOutOfBounds = R"pb(
  interface_name: "adio_interface"
  digital_input_variable: { variable_name: "input_array" array_index: 3 }
)pb";

constexpr absl::string_view kNamedAnalogInput = R"pb(
  interface_name: "adio_interface"
  analog_input_variables: {
    variables: { variable_name: "input" alias: "input" }
    # We're using the same variable name here since for testing aliases we don't
    # care about the actual variable name.
    variables: { variable_name: "input" alias: "input2" }
  }
)pb";

constexpr absl::string_view kNamedDigitalOutput = R"pb(
  interface_name: "adio_interface"
  digital_output_variable: { variable_name: "output" }
)pb";

constexpr absl::string_view kNamedDigitalOutputArrayField = R"pb(
  interface_name: "adio_interface"
  digital_output_variable: { variable_name: "output_array" array_index: 1 }
)pb";

constexpr absl::string_view kNamedDigitalOutputArrayFieldOutOfBounds = R"pb(
  interface_name: "adio_interface"
  digital_output_variable: { variable_name: "output_array" array_index: 3 }
)pb";

constexpr absl::string_view kNamedAnalogOutput = R"pb(
  interface_name: "adio_interface"
  analog_output_variables: {
    variables: { variable_name: "output" alias: "output" }
    # We're using the same variable name here since for testing aliases we don't
    # care about the actual variable name.
    variables: { variable_name: "output" alias: "output2" }
  }
)pb";

// Helper struct to get the unsigned integral type given the bit size.
template <std::size_t bit_size>
struct UInt {};

// Specialization of UInt<> for the bit sizes 1, 8, 16, 32 and 64.
template <>
struct UInt<1> {
  // Single bit types still consume one byte.
  using Type = uint8_t;
};
template <>
struct UInt<8> {
  using Type = uint8_t;
};
template <>
struct UInt<16> {
  using Type = uint16_t;
};
template <>
struct UInt<32> {
  using Type = uint32_t;
};
template <>
struct UInt<64> {
  using Type = uint64_t;
};

TYPED_TEST_SUITE_P(AdioBusComponentTest);

TYPED_TEST_P(AdioBusComponentTest, CreateNamedDigitalInput) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,
                               ParseTextProtoOrDie(kNamedDigitalInput)));
}

TYPED_TEST_P(AdioBusComponentTest, CreateNamedDigitalInputArrayField) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(
                           init_context,

                           ParseTextProtoOrDie(kNamedDigitalInputArrayField)));
}

TYPED_TEST_P(AdioBusComponentTest,
             CreateNamedDigitalInputArrayFieldOutOfBounds) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  EXPECT_THAT(
      AdioBusComponent::Create(
          init_context,
          ParseTextProtoOrDie(kNamedDigitalInputArrayFieldOutOfBounds)),
      StatusIs(absl::StatusCode::kOutOfRange, HasSubstr("out of bounds")));
}

TYPED_TEST_P(AdioBusComponentTest, CreateNamedDigitalOutput) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,

                               ParseTextProtoOrDie(kNamedDigitalOutput)));
}

TYPED_TEST_P(AdioBusComponentTest, CreateNamedDigitalOutputArrayField) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(
          init_context, ParseTextProtoOrDie(kNamedDigitalOutputArrayField)));
}

TYPED_TEST_P(AdioBusComponentTest,
             CreateNamedDigitalOutputArrayFieldOutOfBounds) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  EXPECT_THAT(
      AdioBusComponent::Create(
          init_context,
          ParseTextProtoOrDie(kNamedDigitalOutputArrayFieldOutOfBounds)),
      StatusIs(absl::StatusCode::kOutOfRange, HasSubstr("out of bounds")));
}

TYPED_TEST_P(AdioBusComponentTest, CreateNamedAnalogInput) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,

                               ParseTextProtoOrDie(kNamedAnalogInput)));
}

TYPED_TEST_P(AdioBusComponentTest, CreateNamedAnalogOutput) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,
                               ParseTextProtoOrDie(kNamedAnalogOutput)));
}

TYPED_TEST_P(AdioBusComponentTest, NamedDigitalInputRead) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalInput);
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetInterfaceHandle<intrinsic_fbs::DIOStatus>(
              "adio_interface"));

  EXPECT_EQ(adio_interface->signals()->size(), kBitSize);

  // Create a bitset `test_bitset` representing the min value of the given type.
  using Bitset = std::bitset<kBitSize>;
  const auto min_value = std::numeric_limits<TypeParam>::min();
  Bitset test_bitset(std::bit_cast<typename UInt<kBitSize>::Type>(min_value));

  this->registry_.SetValue(min_value);
  EXPECT_THAT(adio_bus_component->CyclicRead(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  for (std::size_t i = 0; i < kBitSize; ++i) {
    EXPECT_EQ(test_bitset.test(i), adio_interface->signals()->Get(i)->value());
    // We also expect `bit_number` to be set to the bit index.
    EXPECT_EQ(adio_interface->signals()->Get(i)->bit_number(), i);
  }

  // Create a bitset `test_bitset` representing the max value of the given type.
  const auto max_value = std::numeric_limits<TypeParam>::max();
  test_bitset = Bitset(std::bit_cast<typename UInt<kBitSize>::Type>(max_value));

  this->registry_.SetValue(max_value);
  EXPECT_THAT(adio_bus_component->CyclicRead(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  for (std::size_t i = 0; i < kBitSize; ++i) {
    EXPECT_EQ(test_bitset.test(i), adio_interface->signals()->Get(i)->value());
    // We also expect `bit_number` to be set to the bit index.
    EXPECT_EQ(adio_interface->signals()->Get(i)->bit_number(), i);
  }
}

TYPED_TEST_P(AdioBusComponentTest, NamedAnalogOutputWrite) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,
                               ParseTextProtoOrDie(kNamedAnalogOutput)));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetMutableInterfaceHandle<intrinsic_fbs::AIOCommand>(
              "adio_interface"));

  // We expect two signals, one for each alias.
  ASSERT_EQ(adio_interface->signals()->size(), 2);

  // Min and max double values are not representable as the underlying of the
  // bus variable. We expect it to return an error.
  const auto min_value = std::numeric_limits<double>::lowest();
  const auto max_value = std::numeric_limits<double>::max();

  adio_interface->mutable_signals()->GetMutableObject(0)->mutate_value(
      min_value);
  adio_interface->mutable_signals()->GetMutableObject(1)->mutate_value(
      min_value);

  // All tested types have a smaller numeric range than a double.
  if (std::is_same_v<TypeParam, double>) {
    EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
                RealtimeIsOkAndHolds(RequestStatus::kDone));
  } else {
    EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
                RealtimeStatusIs(absl::StatusCode::kInvalidArgument,
                                 HasSubstr("out of range")));
  }

  adio_interface->mutable_signals()->GetMutableObject(0)->mutate_value(
      max_value);

  // All tested types have a small numeric range than a double.
  if (std::is_same_v<TypeParam, double>) {
    EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
                RealtimeIsOkAndHolds(RequestStatus::kDone));
  } else {
    EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
                RealtimeStatusIs(absl::StatusCode::kInvalidArgument,
                                 HasSubstr("out of range")));
  }

  // Using the underlying types the write operations should succeed.
  double lowest_representable_value = std::nexttoward(
      static_cast<double>(std::numeric_limits<TypeParam>::lowest()),
      std::numeric_limits<TypeParam>::lowest());
  adio_interface->mutable_signals()->GetMutableObject(0)->mutate_value(
      lowest_representable_value);
  adio_interface->mutable_signals()->GetMutableObject(1)->mutate_value(
      lowest_representable_value);
  EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  EXPECT_EQ(this->registry_.GetValue(), lowest_representable_value);

  double highest_representable_value = std::nexttoward(
      static_cast<double>(std::numeric_limits<TypeParam>::max()),
      std::numeric_limits<TypeParam>::max());
  adio_interface->mutable_signals()->GetMutableObject(0)->mutate_value(
      highest_representable_value);
  adio_interface->mutable_signals()->GetMutableObject(1)->mutate_value(
      highest_representable_value);
  EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  EXPECT_EQ(this->registry_.GetValue(), highest_representable_value);

  // Check that the aliases are set correctly.
  EXPECT_STREQ(adio_interface->signals()->Get(0)->name()->c_str(), "output");
  EXPECT_STREQ(adio_interface->signals()->Get(1)->name()->c_str(), "output2");
}

TYPED_TEST_P(AdioBusComponentTest, NamedAnalogInputRead) {
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(
      std::unique_ptr<AdioBusComponent> adio_bus_component,
      AdioBusComponent::Create(init_context,
                               ParseTextProtoOrDie(kNamedAnalogInput)));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetInterfaceHandle<intrinsic_fbs::AIOStatus>(
              "adio_interface"));

  const auto min_value = std::numeric_limits<TypeParam>::min();
  this->registry_.SetValue(min_value);

  EXPECT_THAT(adio_bus_component->CyclicRead(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  // We expect two signals, one for each alias.
  ASSERT_EQ(adio_interface->signals()->size(), 2);
  EXPECT_EQ(adio_interface->signals()->Get(0)->value(), min_value);
  EXPECT_EQ(adio_interface->signals()->Get(1)->value(), min_value);

  const auto max_value = std::numeric_limits<TypeParam>::max();
  this->registry_.SetValue(max_value);

  EXPECT_THAT(adio_bus_component->CyclicRead(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));
  // We expect two signals, one for each alias.
  ASSERT_EQ(adio_interface->signals()->size(), 2);
  EXPECT_EQ(adio_interface->signals()->Get(0)->value(), max_value);
  EXPECT_EQ(adio_interface->signals()->Get(1)->value(), max_value);

  // Check that the aliases are set correctly.
  EXPECT_STREQ(adio_interface->signals()->Get(0)->name()->c_str(), "input");
  EXPECT_STREQ(adio_interface->signals()->Get(1)->name()->c_str(), "input2");
}

TYPED_TEST_P(AdioBusComponentTest, NamedDigitalOutputWrite) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalOutput);

  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
              "adio_interface"));

  ASSERT_EQ(adio_interface->signals()->size(), kBitSize);

  // Set all bits in the interface to false.
  for (std::size_t i = 0; i < kBitSize; ++i) {
    adio_interface->mutable_signals()->GetMutableObject(i)->mutate_value(false);
  }

  EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));

  // Create a bitset `test_bitset` representing the value that was written to
  // the variable registry.
  using Bitset = std::bitset<kBitSize>;
  Bitset test_bitset(
      std::bit_cast<typename UInt<kBitSize>::Type>(this->registry_.GetValue()));

  // Expect all bits to be false.
  for (std::size_t i = 0; i < kBitSize; ++i) {
    EXPECT_FALSE(test_bitset.test(i));
  }

  // Set all bits in the interface to true.
  for (std::size_t i = 0; i < kBitSize; ++i) {
    adio_interface->mutable_signals()->GetMutableObject(i)->mutate_value(true);
  }

  EXPECT_THAT(adio_bus_component->CyclicWrite(RequestType::kNormalOperation),
              RealtimeIsOkAndHolds(RequestStatus::kDone));

  // Create a bitset `test_bitset` representing the value that was written to
  // the variable registry.
  test_bitset = Bitset(
      std::bit_cast<typename UInt<kBitSize>::Type>(this->registry_.GetValue()));

  // Expect all bits to be true.
  for (std::size_t i = 0; i < kBitSize; ++i) {
    EXPECT_TRUE(test_bitset.test(i));
  }
}

TYPED_TEST_P(AdioBusComponentTest, DigitalInputPopulatesDefaultAliases) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalInput);
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetInterfaceHandle<intrinsic_fbs::DIOStatus>(
              "adio_interface"));

  EXPECT_EQ(adio_interface->signals()->size(), kBitSize);

  // Check that the aliases are set correctly.
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    EXPECT_STREQ(adio_interface->signals()->Get(bit_index)->name()->c_str(),
                 absl::StrCat(bit_index).c_str());
  }
}

TYPED_TEST_P(AdioBusComponentTest, DigitalInputMapsAliases) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalInput);
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    (*config.mutable_digital_input_variable()
          ->mutable_bit_index_to_alias())[bit_index] =
        absl::StrCat("input_", bit_index);
  }
  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetInterfaceHandle<intrinsic_fbs::DIOStatus>(
              "adio_interface"));

  EXPECT_EQ(adio_interface->signals()->size(), kBitSize);

  // Check that the aliases are set correctly.
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    EXPECT_STREQ(adio_interface->signals()->Get(bit_index)->name()->c_str(),
                 absl::StrCat("input_", bit_index).c_str());
  }
}

TYPED_TEST_P(AdioBusComponentTest, DigitalInputErrorsOnInvalidAlias) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalInput);

  (*config.mutable_digital_input_variable()
        ->mutable_bit_index_to_alias())[kBitSize] = "invalid_index";

  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  EXPECT_THAT(
      AdioBusComponent::Create(init_context, config),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          AllOf(HasSubstr("index"), HasSubstr(absl::StrCat(kBitSize)),
                HasSubstr(config.digital_input_variable().variable_name()))));
}

TYPED_TEST_P(AdioBusComponentTest, DigitalOutputPopulatesDefaultAliases) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalOutput);

  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
              "adio_interface"));

  EXPECT_EQ(adio_interface->signals()->size(), kBitSize);

  // Check that the aliases are set correctly.
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    EXPECT_STREQ(adio_interface->signals()->Get(bit_index)->name()->c_str(),
                 absl::StrCat(bit_index).c_str());
  }
}

TYPED_TEST_P(AdioBusComponentTest, DigitalOutputMapsAliases) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalOutput);
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    (*config.mutable_digital_output_variable()
          ->mutable_bit_index_to_alias())[bit_index] =
        absl::StrCat("output_", bit_index);
  }

  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  ASSERT_OK_AND_ASSIGN(std::unique_ptr<AdioBusComponent> adio_bus_component,
                       AdioBusComponent::Create(init_context, config));

  ASSERT_OK_AND_ASSIGN(
      auto adio_interface,
      this->GetHardwareInterfaceRegistry()
          .template GetMutableInterfaceHandle<intrinsic_fbs::DIOCommand>(
              "adio_interface"));

  EXPECT_EQ(adio_interface->signals()->size(), kBitSize);

  // Check that the aliases are set correctly.
  for (std::size_t bit_index = 0; bit_index < kBitSize; ++bit_index) {
    EXPECT_STREQ(adio_interface->signals()->Get(bit_index)->name()->c_str(),
                 absl::StrCat("output_", bit_index).c_str());
  }
}

TYPED_TEST_P(AdioBusComponentTest, DigitalOutputErrorsOnInvalidAlias) {
  constexpr std::size_t kBitSize =
      std::is_same_v<TypeParam, bool> ? 1 : sizeof(TypeParam) * 8;

  intrinsic_proto::icon::v1::AdioBusComponent config =
      ParseTextProtoOrDie(kNamedDigitalOutput);

  (*config.mutable_digital_output_variable()
        ->mutable_bit_index_to_alias())[kBitSize] = "invalid_index";

  fieldbus::DeviceInitContext init_context = this->GetDeviceInitContext();
  EXPECT_THAT(
      AdioBusComponent::Create(init_context, config),
      StatusIs(
          absl::StatusCode::kInvalidArgument,
          AllOf(HasSubstr("index"), HasSubstr(absl::StrCat(kBitSize)),
                HasSubstr(config.digital_output_variable().variable_name()))));
}

REGISTER_TYPED_TEST_SUITE_P(
    AdioBusComponentTest, CreateNamedDigitalInput,
    CreateNamedDigitalInputArrayField,
    CreateNamedDigitalInputArrayFieldOutOfBounds, CreateNamedDigitalOutput,
    CreateNamedDigitalOutputArrayField,
    CreateNamedDigitalOutputArrayFieldOutOfBounds, CreateNamedAnalogInput,
    CreateNamedAnalogOutput, NamedDigitalInputRead, NamedAnalogInputRead,
    NamedDigitalOutputWrite, NamedAnalogOutputWrite,
    DigitalInputPopulatesDefaultAliases, DigitalInputMapsAliases,
    DigitalInputErrorsOnInvalidAlias, DigitalOutputPopulatesDefaultAliases,
    DigitalOutputMapsAliases, DigitalOutputErrorsOnInvalidAlias);

using TestTypes =
    ::testing::Types<uint8_t, uint16_t, uint32_t, uint64_t, int8_t, int16_t,
                     int32_t, int64_t, float, double, bool>;
INSTANTIATE_TYPED_TEST_SUITE_P(AdioBusComponentTest, AdioBusComponentTest,
                               TestTypes);

}  // namespace
}  // namespace intrinsic::adio
