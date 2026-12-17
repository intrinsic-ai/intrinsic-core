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

#include "intrinsic/icon/hal/lib/fieldbus/process_variable.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <sys/types.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <list>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "absl/status/status_matchers.h"
#include "internal/testing.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/util/demangle.h"

namespace intrinsic::fieldbus {
namespace {

// For the test of `ProcessVariable` we need a mixture of type and value
// parameterized tests. Type parameterized, because we want to evaluate
// different types of how data may be stored in the buses process memory
// (internal) as opposed to how someone might want to use it (external).
// Although we only support a limited number of allowed/compatible data type
// conversions, we still test that for incompatible combinations, the
// implementation will generate an error. The tests are value parameterized
// because for each combination of external and internal type, we want to test
// min, max and a few typical values inside the range of both data types.

// The data for one tests consists of two type definitions, a value, offset and
// a name for the test. Internal refers to the variable inside a bus's process
// data layout, whereas External refers to how that value will be used, i.e. the
// type into which the bus variable will be read, or from which the bus variable
// will be written.
template <typename InternalType, typename ExternalType>
struct TestData {
  // Constructor. Will automatically set the `test_name`.
  TestData(InternalType _value, uint8_t _bit_offset);

  InternalType value;
  std::uint8_t bit_offset;
  std::string test_name;
};

// Defines the "list" of InternalType-ExternalType pairs that are evaluated
// with these tests. We don't expect read/write to work for all these
// combinations, but read/write shall fail reasonably for incompatible
// combinations. Thus, we build this exhaustive list of combinations of
// InternalType and ExternalType.
using VariableTypePairs = std::tuple<
    // InternalType is uint8_t.
    std::pair<uint8_t, uint8_t>, std::pair<uint8_t, int8_t>,
    std::pair<uint8_t, uint16_t>, std::pair<uint8_t, int16_t>,
    std::pair<uint8_t, uint32_t>, std::pair<uint8_t, int32_t>,
    std::pair<uint8_t, uint64_t>, std::pair<uint8_t, int64_t>,
    std::pair<uint8_t, float>, std::pair<uint8_t, double>,
    std::pair<uint8_t, std::bitset<8>>,
    // InternalType is int8_t.
    std::pair<int8_t, uint8_t>, std::pair<int8_t, int8_t>,
    std::pair<int8_t, uint16_t>, std::pair<int8_t, int16_t>,
    std::pair<int8_t, uint32_t>, std::pair<int8_t, int32_t>,
    std::pair<int8_t, uint64_t>, std::pair<int8_t, int64_t>,
    std::pair<int8_t, float>, std::pair<int8_t, double>,
    std::pair<int8_t, std::bitset<8>>,
    // InternalType is uint16_t.
    std::pair<uint16_t, uint8_t>, std::pair<uint16_t, int8_t>,
    std::pair<uint16_t, uint16_t>, std::pair<uint16_t, int16_t>,
    std::pair<uint16_t, uint32_t>, std::pair<uint16_t, int32_t>,
    std::pair<uint16_t, uint64_t>, std::pair<uint16_t, int64_t>,
    std::pair<uint16_t, float>, std::pair<uint16_t, double>,
    std::pair<uint16_t, std::bitset<16>>,
    // InternalType is int16_t.
    std::pair<int16_t, uint8_t>, std::pair<int16_t, int8_t>,
    std::pair<int16_t, uint16_t>, std::pair<int16_t, int16_t>,
    std::pair<int16_t, uint32_t>, std::pair<int16_t, int32_t>,
    std::pair<int16_t, uint64_t>, std::pair<int16_t, int64_t>,
    std::pair<int16_t, float>, std::pair<int16_t, double>,
    std::pair<int16_t, std::bitset<16>>,
    // InternalType is uint32_t.
    std::pair<uint32_t, uint8_t>, std::pair<uint32_t, int8_t>,
    std::pair<uint32_t, uint16_t>, std::pair<uint32_t, int16_t>,
    std::pair<uint32_t, uint32_t>, std::pair<uint32_t, int32_t>,
    std::pair<uint32_t, uint64_t>, std::pair<uint32_t, int64_t>,
    std::pair<uint32_t, float>, std::pair<uint32_t, double>,
    std::pair<uint32_t, std::bitset<32>>,
    // InternalType is int32_t.
    std::pair<int32_t, uint8_t>, std::pair<int32_t, int8_t>,
    std::pair<int32_t, uint16_t>, std::pair<int32_t, int16_t>,
    std::pair<int32_t, uint32_t>, std::pair<int32_t, int32_t>,
    std::pair<int32_t, uint64_t>, std::pair<int32_t, int64_t>,
    std::pair<int32_t, float>, std::pair<int32_t, double>,
    std::pair<int32_t, std::bitset<32>>,
    // InternalType is uint64_t.
    std::pair<uint64_t, uint8_t>, std::pair<uint64_t, int8_t>,
    std::pair<uint64_t, uint16_t>, std::pair<uint64_t, int16_t>,
    std::pair<uint64_t, uint32_t>, std::pair<uint64_t, int32_t>,
    std::pair<uint64_t, uint64_t>, std::pair<uint64_t, int64_t>,
    std::pair<uint64_t, float>, std::pair<uint64_t, double>,
    std::pair<uint64_t, std::bitset<64>>,
    // InternalType is int64_t.
    std::pair<int64_t, uint8_t>, std::pair<int64_t, int8_t>,
    std::pair<int64_t, uint16_t>, std::pair<int64_t, int16_t>,
    std::pair<int64_t, uint32_t>, std::pair<int64_t, int32_t>,
    std::pair<int64_t, uint64_t>, std::pair<int64_t, int64_t>,
    std::pair<int64_t, float>, std::pair<int64_t, double>,
    std::pair<int64_t, std::bitset<64>>,
    // InternalType is float.
    std::pair<float, uint8_t>, std::pair<float, int8_t>,
    std::pair<float, uint16_t>, std::pair<float, int16_t>,
    std::pair<float, uint32_t>, std::pair<float, int32_t>,
    std::pair<float, uint64_t>, std::pair<float, int64_t>,
    std::pair<float, float>, std::pair<float, double>,
    std::pair<float, std::bitset<32>>,
    // InternalType is double.
    std::pair<double, uint8_t>, std::pair<double, int8_t>,
    std::pair<double, uint16_t>, std::pair<double, int16_t>,
    std::pair<double, uint32_t>, std::pair<double, int32_t>,
    std::pair<double, uint64_t>, std::pair<double, int64_t>,
    std::pair<double, float>, std::pair<double, double>,
    std::pair<double, std::bitset<64>>,
    // InternalType is bitset.
    std::pair<std::bitset<8>, uint8_t>, std::pair<std::bitset<8>, int8_t>,
    std::pair<std::bitset<16>, uint16_t>, std::pair<std::bitset<16>, int16_t>,
    std::pair<std::bitset<32>, uint32_t>, std::pair<std::bitset<32>, int32_t>,
    std::pair<std::bitset<64>, uint64_t>, std::pair<std::bitset<64>, int64_t>,
    std::pair<std::bitset<32>, float>, std::pair<std::bitset<64>, double>,
    // Some special cases for bitsets.
    std::pair<std::bitset<0>, std::bitset<0>>,
    std::pair<std::bitset<3>, std::bitset<3>>>;

// Since we support std::bitset as both internal and external type, the
// following section introduces a few helpers to more easily deal with
// situations, where the test cases need to work with both arithmetic types and
// with bitset.

// Is the identity for arithmetic types, but returns an unsigned integral value
// for bitsets.
template <typename T>
auto AsValue(const T& value) {
  if constexpr (ProcessVariable::is_bitset<T>::value) {
    return value.to_ullong();
  } else {
    return value;
  }
}

// Returns the lowest numerical limit of T, when T is arithmetic and 0 for
// bitsets.
template <typename T>
constexpr auto Lowest() {
  if constexpr (ProcessVariable::is_bitset<T>::value) {
    return 0;
  } else {
    return std::numeric_limits<T>::lowest();
  }
}

// Returns the highest (max) numerical limit of T, when T is arithmetic and the
// highest representable number when T is a bitset.
template <typename T>
constexpr auto Highest() {
  if constexpr (ProcessVariable::is_bitset<T>::value) {
    constexpr std::size_t N = ProcessVariable::bitsizeof<T>();
    return (uint64_t{1} << (N - 1)) + ((uint64_t{1} << (N - 1)) - 1);
  } else {
    return std::numeric_limits<T>::max();
  }
}

// Specialization of `Highest` for when T is a std::bitset with zero bits.
template <>
constexpr auto Highest<std::bitset<0>>() {
  return uint64_t{0};
}

// For each combination of internal and external types, we will test with
// different `value`s. Thus we define `TestDataSet` as a list of
// `TestData` instances. See `CreateTestDataSet` below!
template <typename InternalType, typename ExternalType>
using TestDataSet = std::list<TestData<InternalType, ExternalType>>;

// Helper to generate more human readable output for the template types used.
template <typename T>
inline std::string GetTypeName() {
  return ::intrinsic::Demangle<T>();
}

// Implementation of the `TestData` constructor above.
template <typename InternalType, typename ExternalType>
TestData<InternalType, ExternalType>::TestData(InternalType _value,
                                               uint8_t _bit_offset)
    : value(_value),
      bit_offset(_bit_offset),
      test_name(absl::StrCat(
          "test_case: internal ", GetTypeName<InternalType>(), " as external ",
          GetTypeName<ExternalType>(), " when value is ",
          AsValue<InternalType>(value), " and bit_offset is ",
          static_cast<uint32_t>(bit_offset))) {}

// Helper to create typical test cases per combination of InternalType and
// ExternalType.
template <typename InternalType, typename ExternalType>
TestDataSet<InternalType, ExternalType> CreateTestDataSet() {
  // List of test cases for each combination.
  // We use "/ 3" and "/ 3 * 2" since it creates binary alternating patterns
  // of 0s and 1s (at least for integral types).
  TestDataSet<InternalType, ExternalType> result{
      TestData<InternalType, ExternalType>(0, /*bit_offset=*/0),
      TestData<InternalType, ExternalType>(255 / 3,
                                           /*bit_offset=*/0),
      TestData<InternalType, ExternalType>(Highest<InternalType>(),
                                           /*bit_offset=*/0),
      TestData<InternalType, ExternalType>(Highest<InternalType>() / 3,
                                           /*bit_offset=*/0),
      TestData<InternalType, ExternalType>(Highest<InternalType>() / 3 * 2,
                                           /*bit_offset=*/0),
      TestData<InternalType, ExternalType>(0, /*bit_offset=*/3),
      TestData<InternalType, ExternalType>(255 / 3,
                                           /*bit_offset=*/3),
      TestData<InternalType, ExternalType>(Highest<InternalType>(),
                                           /*bit_offset=*/3),
      TestData<InternalType, ExternalType>(Highest<InternalType>() / 3,
                                           /*bit_offset=*/3),
      TestData<InternalType, ExternalType>(Highest<InternalType>() / 3 * 2,
                                           /*bit_offset=*/3)};
  // For signed types let's also explore the negative equivalents to the
  // values above.
  if (std::is_signed_v<InternalType>) {
    result.insert(
        result.end(),
        {TestData<InternalType, ExternalType>(Lowest<InternalType>(),
                                              /*bit_offset=*/0),
         TestData<InternalType, ExternalType>(Lowest<InternalType>() / 3,
                                              /*bit_offset=*/0),
         TestData<InternalType, ExternalType>(Lowest<InternalType>() / 3 * 2,
                                              /*bit_offset=*/0),
         TestData<InternalType, ExternalType>(Lowest<InternalType>(),
                                              /*bit_offset=*/3),
         TestData<InternalType, ExternalType>(Lowest<InternalType>() / 3,
                                              /*bit_offset=*/3),
         TestData<InternalType, ExternalType>(Lowest<InternalType>() / 3 * 2,
                                              /*bit_offset=*/3)});
  }
  return result;
}

// Remember `VariableTypePairs` above? The following template "magic" helps
// turning that tuple of pairs of external and internal type into the types
// used in the test fixture and for declaring the type parameterized tests.
template <typename>
struct VariableTypePairsTo;

// Template specialization of `VariableTypePairsTo` used to declare the
// `testing::Types` and tuple of `TestDataSet`s.
template <typename... VariableTypePairs>
struct VariableTypePairsTo<std::tuple<VariableTypePairs...>> {
  // For use in INSTANTIATE_TYPED_TEST_SUITE_P.
  using TestingTypes = ::testing::Types<VariableTypePairs...>;
  // For use in the `ProcessVariableTest` fixture.
  using TestDataTuple =
      std::tuple<TestDataSet<typename VariableTypePairs::first_type,
                             typename VariableTypePairs::second_type>...>;

  // Creates the `TestDataTuple` for the `ProcessVariableTest` fixture.
  static TestDataTuple CreateTestDataTuple() {
    return {CreateTestDataSet<typename VariableTypePairs::first_type,
                              typename VariableTypePairs::second_type>()...};
  }
};

// Test fixture for the `ProcessVariable` implementation.
// `TypePair` will a pair of `InternalType` and `ExternalType` as specified in
// `VariableTypePairs` above. The fixture will be instantiated for each pair
// in `VariableTypePairs`.
template <typename TypePair>
class ProcessVariableTest : public ::testing::Test {
 public:
  using InternalType = std::tuple_element_t<0, TypePair>;
  using ExternalType = std::tuple_element_t<1, TypePair>;
  using TypedTestDataSet = TestDataSet<InternalType, ExternalType>;

  // Constructor.
  // The actual `TestDataSet` to be used with the `TypePair` will be taken
  // from `test_data_` based on matching types.
  ProcessVariableTest() : params_{std::get<TypedTestDataSet>(test_data_)} {};

 protected:
  // Tuple of all `TestDataSet`s for each pair in `VariableTypePairs`.
  VariableTypePairsTo<VariableTypePairs>::TestDataTuple test_data_ =
      VariableTypePairsTo<VariableTypePairs>::CreateTestDataTuple();

  // The `TestDataSet` to be used for a particular `TypePair`.
  TypedTestDataSet params_;
};

TYPED_TEST_SUITE_P(ProcessVariableTest);

// Helper to turn a type T into the corresponding `ProcessVariable::Type`.
// In use, the ProcessVariable::Type will in many cases only be known at
// runtime, while in these tests the type is known at compile time. With this
// function we derive the runtime `ProcessVariable::Type` from the compile-time
// type.
template <typename T>
constexpr ProcessVariable::Type GetProcessVariableType() {
  if (std::is_floating_point<T>::value && sizeof(T) == 4) {
    return ProcessVariable::kFloat;
  } else if (std::is_floating_point<T>::value && sizeof(T) == 8) {
    return ProcessVariable::kDouble;
  } else if (std::is_signed<T>::value) {
    return ProcessVariable::kSignedIntegral;
  } else if (std::is_unsigned<T>::value ||
             ProcessVariable::is_bitset<T>::value) {
    return ProcessVariable::kUnsignedIntegral;
  } else {
    return ProcessVariable::kUnknown;
  }
}

// Helper to determine whether types are compatible (i.e. read/write from one
// type to the other is allowed). Needs to match the criteria implemented in
// `ProcessVariable::IsCompatibleType`, however it's simpler here, since we can
// decide based on compile-time type information, whereas
// `ProcessVariable::IsCompatibleType` needs to decide based on runtime
// parameters.
template <typename InternalType, typename ExternalType>
bool TypesAreCompatible() {
  constexpr auto internal_type_bit_size =
      ProcessVariable::bitsizeof<InternalType>();
  constexpr auto external_type_bit_size =
      ProcessVariable::bitsizeof<ExternalType>();

  constexpr bool are_sizes_valid =
      (internal_type_bit_size > 0) && (external_type_bit_size > 0);
  constexpr bool are_types_identical =
      std::is_same_v<InternalType, ExternalType>;

  constexpr bool are_both_floating_point =
      std::is_floating_point_v<InternalType> &&
      std::is_floating_point_v<ExternalType>;
  constexpr bool are_both_same_size =
      internal_type_bit_size == external_type_bit_size;

  constexpr bool is_internal_type_unsigned_integral =
      std::is_integral_v<InternalType> && std::is_unsigned_v<InternalType>;
  constexpr bool is_internal_type_signed_integral =
      std::is_integral_v<InternalType> && std::is_signed_v<InternalType>;
  if constexpr (std::is_enum_v<InternalType>) {
    is_internal_type_unsigned_integral |=
        std::is_unsigned_v<std::underlying_type_t<InternalType>>;
    is_internal_type_signed_integral =
        std::is_signed_v<std::underlying_type_t<InternalType>>;
  }
  constexpr bool is_external_type_unsigned_integral =
      std::is_integral_v<ExternalType> && std::is_unsigned_v<ExternalType>;
  constexpr bool is_external_type_signed_integral =
      std::is_integral_v<ExternalType> && std::is_signed_v<ExternalType>;
  if constexpr (std::is_enum_v<ExternalType>) {
    is_external_type_unsigned_integral =
        std::is_unsigned_v<std::underlying_type_t<ExternalType>>;
    is_external_type_signed_integral =
        std::is_signed_v<std::underlying_type_t<ExternalType>>;
  }

  constexpr bool are_both_unsigned_integral_or_bitset =
      (is_internal_type_unsigned_integral ||
       ProcessVariable::is_bitset<InternalType>::value) &&
      (is_external_type_unsigned_integral ||
       ProcessVariable::is_bitset<ExternalType>::value);

  constexpr bool are_both_signed_integral =
      is_internal_type_signed_integral && is_external_type_signed_integral;

  return are_sizes_valid && are_both_same_size &&
         (are_types_identical || are_both_floating_point ||
          are_both_unsigned_integral_or_bitset || are_both_signed_integral);
}

template <typename InternalType, typename ExternalType>
bool TypesAreCompatibleWhenSignednessIsIgnored() {
  constexpr auto internal_type_bit_size =
      ProcessVariable::bitsizeof<InternalType>();
  constexpr auto external_type_bit_size =
      ProcessVariable::bitsizeof<ExternalType>();

  constexpr bool are_sizes_valid =
      (internal_type_bit_size > 0) && (external_type_bit_size > 0);
  constexpr bool are_types_identical =
      std::is_same_v<InternalType, ExternalType>;

  constexpr bool are_both_floating_point =
      std::is_floating_point_v<InternalType> &&
      std::is_floating_point_v<ExternalType>;
  constexpr bool are_both_same_size =
      internal_type_bit_size == external_type_bit_size;

  constexpr bool are_both_integral_or_bitset_or_enum =
      (std::is_integral_v<InternalType> ||
       ProcessVariable::is_bitset<InternalType>::value ||
       std::is_enum_v<InternalType>) &&
      (std::is_integral_v<ExternalType> ||
       ProcessVariable::is_bitset<ExternalType>::value ||
       std::is_enum_v<ExternalType>);

  return are_sizes_valid && are_both_same_size &&
         (are_types_identical || are_both_floating_point ||
          are_both_integral_or_bitset_or_enum);
}

TYPED_TEST_P(ProcessVariableTest, IsCompatibleType) {
  using InternalType = std::tuple_element_t<0, TypeParam>;
  using ExternalType = std::tuple_element_t<1, TypeParam>;
  for (const auto& param : this->params_) {
    ProcessVariable var(nullptr, GetProcessVariableType<InternalType>(),
                        ProcessVariable::bitsizeof<InternalType>(),
                        param.bit_offset);

    const bool types_are_compatible =
        TypesAreCompatible<InternalType, ExternalType>();
    if (types_are_compatible) {
      EXPECT_THAT(var.IsCompatibleType<ExternalType>(),
                  intrinsic::icon::RealtimeIsOk())
          << param.test_name;
    }
    EXPECT_EQ(var.IsCompatibleType<ExternalType>().ok(),
              (TypesAreCompatible<InternalType, ExternalType>()))
        << param.test_name;
  }
}

TYPED_TEST_P(ProcessVariableTest, IsCompatibleTypeWhenSignednessIsIgnored) {
  using InternalType = std::tuple_element_t<0, TypeParam>;
  using ExternalType = std::tuple_element_t<1, TypeParam>;
  for (const auto& param : this->params_) {
    ProcessVariable var(nullptr, GetProcessVariableType<InternalType>(),
                        ProcessVariable::bitsizeof<InternalType>(),
                        param.bit_offset);

    const bool types_are_compatible =
        TypesAreCompatibleWhenSignednessIsIgnored<InternalType, ExternalType>();
    if (types_are_compatible) {
      EXPECT_THAT(
          var.IsCompatibleType<ExternalType>(/*ignore_signedness=*/true),
          intrinsic::icon::RealtimeIsOk())
          << param.test_name;
    }
    EXPECT_EQ(
        var.IsCompatibleType<ExternalType>(/*ignore_signedness=*/true).ok(),
        (TypesAreCompatibleWhenSignednessIsIgnored<InternalType,
                                                   ExternalType>()))
        << param.test_name;
  }
}

// Helper to prepare a process image at `data` with `value` considering
// `bit_offset`.
// All memory adjacent to `value` will be zeroed.
template <typename InternalType>
void WriteWithBitOffset(const InternalType& value, uint8_t bit_offset,
                        std::array<uint64_t, 2>& data) {
  // Zero the target memory.
  std::fill_n(data.begin(), data.size(), uint64_t{0});

  // Make a copy of `value` into the zeroed memory space.
  std::memcpy(data.data(), &value, sizeof(value));

  // Since the following bytes have been zero'ed, we can obtain a raw-64-bit
  // representation of the value.
  uint64_t raw_value = data[0];

  // Apply the offset.
  data[0] = raw_value << bit_offset;
  // If `InternalType` has a size of 8 byte, we might have moved up to
  // `bit_offset` bits away, so let's recreate them.
  if (bit_offset > 0) {
    data[1] =
        raw_value >> (ProcessVariable::bitsizeof<uint64_t>() - bit_offset);
  }
}

TYPED_TEST_P(ProcessVariableTest, ReadWorks) {
  using InternalType = std::tuple_element_t<0, TypeParam>;
  using ExternalType = std::tuple_element_t<1, TypeParam>;
  // The artificial process image, used to store and then read the data from.
  std::array<uint64_t, 2> process_data;
  uint8_t* data = reinterpret_cast<uint8_t*>(process_data.data());

  for (const auto& param : this->params_) {
    WriteWithBitOffset(param.value, param.bit_offset, process_data);
    ProcessVariable var(data, GetProcessVariableType<InternalType>(),
                        ProcessVariable::bitsizeof<InternalType>(),
                        param.bit_offset);
    EXPECT_EQ(var.bit_size(), ProcessVariable::bitsizeof<InternalType>());
    if (TypesAreCompatible<InternalType, ExternalType>()) {
      INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(ExternalType external_value,
                                        var.Read<ExternalType>());
      EXPECT_EQ(AsValue<ExternalType>(external_value),
                AsValue<InternalType>(param.value))
          << param.test_name;
    } else {
      // If types are not compatible, `Read` shall return an error.
      EXPECT_THAT(var.Read<ExternalType>(),
                  ::testing::Not(intrinsic::icon::RealtimeIsOk()))
          << param.test_name;
    }
  }
}

TYPED_TEST_P(ProcessVariableTest, WriteWorks) {
  using InternalType = std::tuple_element_t<0, TypeParam>;
  using ExternalType = std::tuple_element_t<1, TypeParam>;
  // The artificial process image, used to write the data to.
  std::array<uint64_t, 2> process_data;
  uint8_t* data = reinterpret_cast<uint8_t*>(process_data.data());
  // The artificial process image that'll contain the expected process image.
  std::array<uint64_t, 2> expected_process_data;
  ExternalType external_value = 0;

  for (const auto& param : this->params_) {
    external_value = 0;
    // Prepare the expected process image.
    memset(expected_process_data.data(), 0, sizeof(expected_process_data));
    memset(process_data.data(), 0, sizeof(process_data));
    if (TypesAreCompatible<InternalType, ExternalType>()) {
      WriteWithBitOffset(AsValue<InternalType>(param.value), param.bit_offset,
                         expected_process_data);
      external_value =
          static_cast<ExternalType>(AsValue<InternalType>(param.value));
    }
    ProcessVariable var(data, GetProcessVariableType<InternalType>(),
                        ProcessVariable::bitsizeof<InternalType>(),
                        param.bit_offset);
    EXPECT_EQ(var.bit_size(), ProcessVariable::bitsizeof<InternalType>());
    auto write_result = var.Write(external_value);
    if (TypesAreCompatible<InternalType, ExternalType>()) {
      EXPECT_THAT(write_result, intrinsic::icon::RealtimeIsOk())
          << param.test_name;
      EXPECT_THAT(process_data, ::testing::Eq(expected_process_data))
          << param.test_name;
    } else {
      EXPECT_THAT(write_result, ::testing::Not(intrinsic::icon::RealtimeIsOk()))
          << param.test_name;
    }
  }
}

TYPED_TEST_P(ProcessVariableTest, WriteThenReadPreserveAdjacentBits) {
  using InternalType = std::tuple_element_t<0, TypeParam>;
  using ExternalType = std::tuple_element_t<1, TypeParam>;

  // No need to test if writing would fail anyways.
  if (!TypesAreCompatible<InternalType, ExternalType>()) {
    return;
  }

  // Creates a "low" mask for a variable with the given `bit_size` and
  // `bit_offset`.
  auto LowByteMask = [](std::size_t bit_size, std::size_t bit_offset) {
    uint64_t ones = std::numeric_limits<uint64_t>::max();
    uint64_t max_value =
        (uint64_t{1} << (bit_size - 1)) + ((uint64_t{1} << (bit_size - 1))) - 1;
    uint64_t mask = max_value << bit_offset;
    return ones ^ mask;
  };
  // Creates a "high" mask for a variable with the given `bit_size` and
  // `bit_offset`.
  auto HighByteMask = [](std::size_t bit_size, std::size_t bit_offset) {
    uint64_t ones = std::numeric_limits<uint64_t>::max();
    if (bit_size + bit_offset <= 64) {
      return ones;
    }

    return ones << bit_offset;
  };

  // The artificial process image, used to write the data to.
  std::array<uint64_t, 2> zero_process_data;
  std::array<uint64_t, 2> one_process_data;
  uint8_t* zero_data = reinterpret_cast<uint8_t*>(zero_process_data.data());
  uint8_t* one_data = reinterpret_cast<uint8_t*>(one_process_data.data());

  for (const auto& param : this->params_) {
    ProcessVariable zero_var(zero_data, GetProcessVariableType<InternalType>(),
                             ProcessVariable::bitsizeof<InternalType>(),
                             param.bit_offset);
    ProcessVariable one_var(one_data, GetProcessVariableType<InternalType>(),
                            ProcessVariable::bitsizeof<InternalType>(),
                            param.bit_offset);

    // Initialize the process memory.
    memset(zero_process_data.data(), 0, sizeof(zero_process_data));
    memset(one_process_data.data(), 255, sizeof(one_process_data));

    // Write data.
    EXPECT_OK(zero_var.Write(param.value)) << param.test_name;
    EXPECT_OK(one_var.Write(param.value)) << param.test_name;

    // Read data equals written data.
    EXPECT_EQ(AsValue<ExternalType>(zero_var.ReadUnchecked<ExternalType>()),
              AsValue<InternalType>(param.value))
        << param.test_name;
    EXPECT_EQ(AsValue<ExternalType>(one_var.ReadUnchecked<ExternalType>()),
              AsValue<InternalType>(param.value))
        << param.test_name;

    // Is zero under mask, i.e. did we NOT falsely put a 1 in any bit adjacent
    // to the actual value?
    uint64_t low_byte_mask = LowByteMask(
        ProcessVariable::bitsizeof<InternalType>(), param.bit_offset);
    uint64_t high_byte_mask = HighByteMask(
        ProcessVariable::bitsizeof<InternalType>(), param.bit_offset);

    uint64_t expected_zero = zero_process_data[0] & low_byte_mask;
    EXPECT_EQ(expected_zero, 0) << param.test_name;
    expected_zero = zero_process_data[1] & high_byte_mask;
    EXPECT_EQ(expected_zero, 0) << param.test_name;

    // Is one under mask, i.e. did we NOT falsely put a 0 in any bit adjacent
    // to the actual value?
    expected_zero = (one_process_data[0] & low_byte_mask) ^ low_byte_mask;
    EXPECT_EQ(expected_zero, 0) << param.test_name;
    expected_zero = (one_process_data[1] & high_byte_mask) ^ high_byte_mask;
    EXPECT_EQ(expected_zero, 0) << param.test_name;
  }
}

REGISTER_TYPED_TEST_SUITE_P(ProcessVariableTest, IsCompatibleType,
                            IsCompatibleTypeWhenSignednessIsIgnored, ReadWorks,
                            WriteWorks, WriteThenReadPreserveAdjacentBits);
INSTANTIATE_TYPED_TEST_SUITE_P(
    ProcessVariable, ProcessVariableTest,
    VariableTypePairsTo<VariableTypePairs>::TestingTypes);

TEST(ProcessVariable, ReadsDefaultWhenBitSizeIsZero) {
  uint8_t data = 255;  // All ones.
  constexpr std::size_t kZeroBitSize = 0;
  constexpr std::size_t kZeroBitOffset = 0;
  ProcessVariable var(&data, ProcessVariable::kUnsignedIntegral, kZeroBitSize,
                      kZeroBitOffset);

  EXPECT_THAT(var.ReadUnchecked<uint8_t>(), ::testing::Eq(uint8_t{}));
  EXPECT_THAT(var.ReadUnchecked<uint16_t>(), ::testing::Eq(uint16_t{}));
  EXPECT_THAT(var.ReadUnchecked<uint32_t>(), ::testing::Eq(uint32_t{}));
  EXPECT_THAT(var.ReadUnchecked<uint64_t>(), ::testing::Eq(uint64_t{}));
  EXPECT_THAT(var.ReadUnchecked<int8_t>(), ::testing::Eq(int8_t{}));
  EXPECT_THAT(var.ReadUnchecked<int16_t>(), ::testing::Eq(int16_t{}));
  EXPECT_THAT(var.ReadUnchecked<int32_t>(), ::testing::Eq(int32_t{}));
  EXPECT_THAT(var.ReadUnchecked<int64_t>(), ::testing::Eq(int64_t{}));
  EXPECT_THAT(var.ReadUnchecked<float>(), ::testing::Eq(float{}));
  EXPECT_THAT(var.ReadUnchecked<double>(), ::testing::Eq(double{}));
  EXPECT_THAT(var.ReadUnchecked<std::bitset<0>>(),
              ::testing::Eq(std::bitset<0>{}));
  EXPECT_THAT(var.ReadUnchecked<std::bitset<3>>(),
              ::testing::Eq(std::bitset<3>{}));
  EXPECT_THAT(var.ReadUnchecked<std::bitset<8>>(),
              ::testing::Eq(std::bitset<8>{}));
}

TEST(ProcessVariable,
     ReadAndWriteStayWithinOccupiedBytesWhenOffsetDoesNotSpill) {
  // Regression for b/587207478: a 1-bit variable at bit_offset=1 occupies
  // exactly 1 byte and must not read or write past the end of a 1-byte buffer.
  std::vector<uint8_t> image = {0b10101010};
  image.shrink_to_fit();
  ProcessVariable var(image.data(), ProcessVariable::kUnsignedIntegral,
                      /*bit_size=*/1, /*bit_offset=*/1);
  EXPECT_EQ(var.ReadRawUnchecked(), 1u);
  var.WriteRawUnchecked(0u);
  EXPECT_EQ(image[0], 0b10101000);
  EXPECT_EQ(var.ReadRawUnchecked(), 0u);

  // A 9-bit variable at bit_offset=1 occupies exactly 2 bytes (1 + 9 <= 16)
  // and must not access byte index 2.
  std::vector<uint8_t> two_byte_image = {0xFF, 0xFF};
  two_byte_image.shrink_to_fit();
  ProcessVariable nine_bit_var(two_byte_image.data(),
                               ProcessVariable::kUnsignedIntegral,
                               /*bit_size=*/9, /*bit_offset=*/1);
  nine_bit_var.WriteRawUnchecked(0x155u);
  EXPECT_EQ(nine_bit_var.ReadRawUnchecked(), 0x155u);
  // Bit 0 of byte 0 and bits 2..7 of byte 1 must stay 1.
  EXPECT_EQ(two_byte_image[0], 0b10101011);
  EXPECT_EQ(two_byte_image[1], 0b11111110);
}

TEST(ProcessVariable, NonByteAlignedSpillPreservesAdjacentBitsAndRoundTrips) {
  // Regression for b/587207729: bit_size=2, bit_offset=7 spills by 1 bit into
  // byte 1. Writing must clear/update only bit 0 of byte 1 (not bits 0..6) and
  // shift the spilled bit by (byte_size * 8 - bit_offset) = 1.
  std::vector<uint8_t> image = {0xFF, 0xFF};
  image.shrink_to_fit();
  ProcessVariable var(image.data(), ProcessVariable::kUnsignedIntegral,
                      /*bit_size=*/2, /*bit_offset=*/7);
  var.WriteRawUnchecked(0b10u);
  EXPECT_EQ(image[0], 0x7F);
  EXPECT_EQ(image[1], 0xFF);
  EXPECT_EQ(var.ReadRawUnchecked(), 0b10u);

  var.WriteRawUnchecked(0b01u);
  EXPECT_EQ(image[0], 0xFF);
  EXPECT_EQ(image[1], 0xFE);
  EXPECT_EQ(var.ReadRawUnchecked(), 0b01u);

  // bit_size=10, bit_offset=7 spans 17 bits -> spills by 1 bit into byte 2.
  std::vector<uint8_t> three_byte_image = {0xFF, 0xFF, 0xFF};
  three_byte_image.shrink_to_fit();
  ProcessVariable ten_bit_var(three_byte_image.data(),
                              ProcessVariable::kUnsignedIntegral,
                              /*bit_size=*/10, /*bit_offset=*/7);
  ten_bit_var.WriteRawUnchecked(0x2AAu);
  EXPECT_EQ(ten_bit_var.ReadRawUnchecked(), 0x2AAu);
  // Adjacent bits 1..7 of byte 2 must stay 1.
  EXPECT_EQ(three_byte_image[2] & 0xFE, 0xFE);

  // bit_size=64, bit_offset=7 spans 71 bits -> 9 bytes.
  std::vector<uint8_t> nine_byte_image(9, 0xFF);
  nine_byte_image.shrink_to_fit();
  ProcessVariable sixty_four_bit_var(nine_byte_image.data(),
                                     ProcessVariable::kUnsignedIntegral,
                                     /*bit_size=*/64, /*bit_offset=*/7);
  constexpr uint64_t kPattern = 0x123456789ABCDEF0ULL;
  sixty_four_bit_var.WriteRawUnchecked(kPattern);
  EXPECT_EQ(sixty_four_bit_var.ReadRawUnchecked(), kPattern);
  EXPECT_EQ(nine_byte_image[0] & 0x7F, 0x7F);
  EXPECT_EQ(nine_byte_image[8] & 0x80, 0x80);
}

TEST(ProcessVariable, WriteRawUncheckedIsNoOpWhenBitSizeIsZero) {
  uint8_t data = 0xA5;
  ProcessVariable var(&data, ProcessVariable::kUnsignedIntegral,
                      /*bit_size=*/0, /*bit_offset=*/0);
  var.WriteRawUnchecked(0xFF);
  EXPECT_EQ(data, 0xA5);
}

// Test for `Highest` with bitset.
// Tests that the `Highest` implementation above returns the correct values
// for std::bitset with different sizes.
template <typename TypePair>
struct BitsetHighestTest : public ::testing::Test {};

TYPED_TEST_SUITE_P(BitsetHighestTest);

TYPED_TEST_P(BitsetHighestTest, HighestIsPowerOf2Minus1) {
  // BitsetType will become std::bitset<0> to std::bitset<64>. See
  // `BitsetTypesT` below!
  using BitsetType = TypeParam;
  uint64_t highest = Highest<BitsetType>();
  const auto number_of_bits = BitsetType().size();
  // Expect all bits to be 1.
  EXPECT_EQ(BitsetType(highest).count(), number_of_bits);
}

TYPED_TEST_P(BitsetHighestTest, BitsizeofReturnsN) {
  // BitsetType will become std::bitset<0> to std::bitset<64>. See
  // `BitsetTypesT` below!
  using BitsetType = TypeParam;
  const auto number_of_bits = BitsetType().size();
  EXPECT_EQ(ProcessVariable::bitsizeof<BitsetType>(), number_of_bits);
}
REGISTER_TYPED_TEST_SUITE_P(BitsetHighestTest, HighestIsPowerOf2Minus1,
                            BitsizeofReturnsN);

// Create ::testing::Types<std::bitset<0>, ..., std::bitset<64>> from integral
// parameter pack `bit_sizes`.
template <std::size_t... bit_sizes>
using BitsetTypesT = ::testing::Types<std::bitset<bit_sizes>...>;
using BitsetTypes =
    BitsetTypesT<0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33,
                 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49,
                 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64>;

INSTANTIATE_TYPED_TEST_SUITE_P(BitsetHighestTest, BitsetHighestTest,
                               BitsetTypes);

TEST(ProcessVariable, NonByteAlignedBitSizesDoNotCorruptAdjacentBitsOrReadOob) {
  // Exact-sized buffer: BIT1 at bit_offset=7 fits within 1 byte; must not
  // touch byte 1.
  std::array<uint8_t, 1> single_byte = {0x80};
  ProcessVariable bit1_at_7(single_byte.data(),
                            ProcessVariable::kUnsignedIntegral,
                            /*bit_size=*/1, /*bit_offset=*/7);
  EXPECT_EQ(bit1_at_7.ReadUnchecked<std::bitset<1>>(), std::bitset<1>(1));
  bit1_at_7.WriteUnchecked(std::bitset<1>(0));
  EXPECT_EQ(single_byte[0], 0x00);

  // BIT10 at bit_offset=2 fits inside 2 bytes; must not touch byte 2.
  std::array<uint8_t, 2> two_bytes = {0xFF, 0xFF};
  ProcessVariable bit10_at_2(two_bytes.data(),
                             ProcessVariable::kUnsignedIntegral,
                             /*bit_size=*/10, /*bit_offset=*/2);
  bit10_at_2.WriteUnchecked(std::bitset<10>(0x155));
  EXPECT_EQ(bit10_at_2.ReadUnchecked<std::bitset<10>>(),
            std::bitset<10>(0x155));
  // Only bits [2..11] change (bits 0..1 of byte 0 and bits 4..7 of byte 1 stay
  // 1).
  EXPECT_EQ(two_bytes[0], 0x57);
  EXPECT_EQ(two_bytes[1], 0xF5);

  // BIT2 at bit_offset=7 spills 1 bit into byte 1; bits 1..7 of byte 1 must
  // remain preserved.
  std::array<uint8_t, 3> buf_zeros = {0x00, 0x00, 0x00};
  ProcessVariable bit2_zeros(buf_zeros.data(),
                             ProcessVariable::kUnsignedIntegral,
                             /*bit_size=*/2, /*bit_offset=*/7);
  bit2_zeros.WriteUnchecked(std::bitset<2>(0b10));
  EXPECT_EQ(buf_zeros[0], 0x00);
  EXPECT_EQ(buf_zeros[1], 0x01);
  EXPECT_EQ(bit2_zeros.ReadUnchecked<std::bitset<2>>(), std::bitset<2>(0b10));

  std::array<uint8_t, 3> buf_ones = {0xFF, 0xFF, 0xFF};
  ProcessVariable bit2_ones(buf_ones.data(), ProcessVariable::kUnsignedIntegral,
                            /*bit_size=*/2, /*bit_offset=*/7);
  bit2_ones.WriteUnchecked(std::bitset<2>(0b01));
  EXPECT_EQ(buf_ones[0], 0xFF);
  EXPECT_EQ(buf_ones[1], 0xFE);
  EXPECT_EQ(bit2_ones.ReadUnchecked<std::bitset<2>>(), std::bitset<2>(0b01));

  // BIT10 at bit_offset=7 spills 1 bit into byte 2; bits 1..7 of byte 2 must
  // remain preserved.
  std::array<uint8_t, 3> buf10 = {0xFF, 0xFF, 0xAA};
  ProcessVariable bit10_at_7(buf10.data(), ProcessVariable::kUnsignedIntegral,
                             /*bit_size=*/10, /*bit_offset=*/7);
  bit10_at_7.WriteUnchecked(std::bitset<10>(0x255));
  EXPECT_EQ(bit10_at_7.ReadUnchecked<std::bitset<10>>(),
            std::bitset<10>(0x255));
  EXPECT_EQ(buf10[0], 0xFF);
  EXPECT_EQ(buf10[1], 0x2A);
  EXPECT_EQ(buf10[2], 0xAB);
}

}  // namespace
}  // namespace intrinsic::fieldbus
