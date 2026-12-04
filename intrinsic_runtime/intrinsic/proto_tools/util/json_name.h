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

#ifndef INTRINSIC_PROTO_TOOLS_UTIL_JSON_NAME_H_
#define INTRINSIC_PROTO_TOOLS_UTIL_JSON_NAME_H_

#include <string>
#include <string_view>

namespace intrinsic {

// Returns the JSON name which protoc uses for a field with the given name if no
// JSON name is specified explicitly, e.g., "foo_bar" becomes "fooBar". Same as
// Protobuf's internal ToJsonName() which is not part of the public API.
std::string ToJsonName(std::string_view field_name);

}  // namespace intrinsic

#endif  // INTRINSIC_PROTO_TOOLS_UTIL_JSON_NAME_H_
