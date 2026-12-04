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

#ifndef INTRINSIC_PROTO_TOOLS_BUILDER_EXTENDED_STATUS_CODES_H_
#define INTRINSIC_PROTO_TOOLS_BUILDER_EXTENDED_STATUS_CODES_H_

#include <cstdint>
#include <string_view>

namespace intrinsic::executive {

inline constexpr std::string_view kProtoBuilderExtendedStatusComponent =
    "ai.intrinsic.proto_builder";
inline constexpr std::string_view kProtoBuilderExtendedStatusFile =
    "intrinsic_runtime/intrinsic/proto_tools/builder/"
    "status_specs_message.binarypb";

// Extended status codes.
// LINT.IfChange(codes)
inline constexpr uint32_t kTypeCannotBeSupported = 11000;
inline constexpr uint32_t kExtensionCannotBeSupported = 11001;
inline constexpr uint32_t kFilePackagesNotEqual = 11100;
inline constexpr uint32_t kFileEditionsNotEqual = 11101;
inline constexpr uint32_t kFileFeaturesNotEqual = 11102;
inline constexpr uint32_t kEnumValueNumbersNotEqual = 11200;
inline constexpr uint32_t kEnumValueNamesNotEqual = 11201;
inline constexpr uint32_t kEnumDefaultValuesNotEqual = 11202;
inline constexpr uint32_t kEnumFeaturesNotEqual = 11203;
inline constexpr uint32_t kFieldNumbersNotEqual = 11300;
inline constexpr uint32_t kMessageFieldNamesNotEqual = 11301;
inline constexpr uint32_t kFieldTypesNotEqual = 11302;
inline constexpr uint32_t kFieldJsonNamesNotEqual = 11303;
inline constexpr uint32_t kFieldDefaultValuesNotEqual = 11304;
inline constexpr uint32_t kFieldPresencesNotEqual = 11305;
inline constexpr uint32_t kFieldFeaturesNotEqual = 11306;
inline constexpr uint32_t kMessageFeaturesNotEqual = 11307;
inline constexpr uint32_t kFieldOneofsNotEqual = 11308;
inline constexpr uint32_t kMessageOneofFeaturesNotEqual = 11309;
inline constexpr uint32_t kMessageFieldInExtensionRange = 11310;
inline constexpr uint32_t kSymbolDefinedInDifferentFiles = 11400;
inline constexpr uint32_t kSymbolDefinedMultipleTimes = 11401;
inline constexpr uint32_t kExtensionExtendeesNotEqual = 11500;
inline constexpr uint32_t kExtensionNumberUsedMultipleTimes = 11501;
// LINT.ThenChange(//intrinsic_runtime/intrinsic/proto_tools/builder/proto_builder.status_specs.pbtxt)

}  // namespace intrinsic::executive

#endif  // INTRINSIC_PROTO_TOOLS_BUILDER_EXTENDED_STATUS_CODES_H_
