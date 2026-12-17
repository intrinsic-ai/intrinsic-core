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

#include "intrinsic_runtime/intrinsic/proto_tools/util/json_name.h"

#include <string>
#include <string_view>

#include "absl/strings/ascii.h"

namespace intrinsic {

// Essentially copied from
// https://github.com/protocolbuffers/protobuf/blob/v37.0-rc1/src/google/protobuf/naming_style.cc#L136.
std::string ToJsonName(std::string_view field_name) {
  std::string json_name;
  json_name.reserve(field_name.size());
  bool capitalize_next = false;
  for (char c : field_name) {
    if (c == '_') {
      capitalize_next = true;
    } else if (capitalize_next) {
      json_name.push_back(absl::ascii_toupper(c));
      capitalize_next = false;
    } else {
      json_name.push_back(c);
    }
  }
  return json_name;
}

}  // namespace intrinsic
