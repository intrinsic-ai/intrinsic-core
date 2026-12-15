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

#include "intrinsic/platform/pubsub/zenoh_util/zenoh_helpers.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"

namespace intrinsic {
namespace {

struct Utf8LeadRule {
  uint8_t length;
  uint8_t min_second;
  uint8_t max_second;
};

Utf8LeadRule ClassifyUtf8Lead(unsigned char c) {
  if (c >= 0xC2 && c <= 0xDF) {
    return {2, 0x80, 0xBF};
  }
  if (c == 0xE0) {
    return {3, 0xA0, 0xBF};
  }
  if (c == 0xED) {
    // Reject UTF-16 surrogate code points U+D800..U+DFFF.
    return {3, 0x80, 0x9F};
  }
  if ((c >= 0xE1 && c <= 0xEC) || (c >= 0xEE && c <= 0xEF)) {
    return {3, 0x80, 0xBF};
  }
  if (c == 0xF0) {
    return {4, 0x90, 0xBF};
  }
  if (c >= 0xF1 && c <= 0xF3) {
    return {4, 0x80, 0xBF};
  }
  if (c == 0xF4) {
    return {4, 0x80, 0x8F};
  }
  return {0, 0, 0};
}

bool IsValidUtf8(absl::string_view sv) {
  const auto* s = reinterpret_cast<const unsigned char*>(sv.data());
  const size_t n = sv.size();
  size_t i = 0;
  while (i < n) {
    if (s[i] < 0x80) {
      ++i;
      continue;
    }
    const Utf8LeadRule rule = ClassifyUtf8Lead(s[i]);
    if (rule.length == 0 || i + rule.length > n) {
      return false;
    }
    if (s[i + 1] < rule.min_second || s[i + 1] > rule.max_second) {
      return false;
    }
    for (uint8_t k = 2; k < rule.length; ++k) {
      if ((s[i + k] & 0xC0) != 0x80) {
        return false;
      }
    }
    i += rule.length;
  }
  return true;
}

absl::Status ValidateKeyexprWildcards(absl::string_view part) {
  for (size_t i = 0; i < part.size(); ++i) {
    if (part[i] == '$') {
      if (i + 1 >= part.size() || part[i + 1] != '*') {
        return absl::InvalidArgumentError(
            "Keyexpr may only use $ as part of $*");
      }
      ++i;  // Consume '*' in "$*".
      continue;
    }
    if (part[i] == '*') {
      return absl::InvalidArgumentError(
          "Keyexpr may only use * as a full * or ** segment, or as $*");
    }
  }
  return absl::OkStatus();
}

struct SegmentScanFlags {
  bool has_non_ascii = false;
  bool has_wildcard = false;
};

absl::Status ValidateSegmentBytes(absl::string_view part, bool allow_wildcards,
                                  SegmentScanFlags& flags) {
  for (unsigned char c : part) {
    if (c == '\0') {
      return absl::InvalidArgumentError("Keyexpr must not contain NUL bytes");
    }
    if (c == '?' || c == '#') {
      return absl::InvalidArgumentError("Keyexpr must not contain ? or #");
    }
    if (c == '*' || c == '$') {
      if (!allow_wildcards) {
        return absl::InvalidArgumentError("Key must not contain *, $, ?, or #");
      }
      flags.has_wildcard = true;
    }
    flags.has_non_ascii = flags.has_non_ascii || (c >= 0x80);
  }
  return absl::OkStatus();
}

absl::Status ValidateZenohSegment(absl::string_view part,
                                  bool allow_wildcards) {
  if (part.empty()) {
    return absl::InvalidArgumentError("Keyexpr must not contain empty parts");
  }
  if (allow_wildcards && (part == "*" || part == "**")) {
    return absl::OkStatus();
  }
  SegmentScanFlags flags;
  if (absl::Status status = ValidateSegmentBytes(part, allow_wildcards, flags);
      !status.ok()) {
    return status;
  }
  if (flags.has_wildcard) {
    if (absl::Status status = ValidateKeyexprWildcards(part); !status.ok()) {
      return status;
    }
  }
  if (flags.has_non_ascii && !IsValidUtf8(part)) {
    return absl::InvalidArgumentError("Keyexpr must be valid UTF-8");
  }
  return absl::OkStatus();
}

absl::Status ValidateZenohKeyInternal(absl::string_view input,
                                      bool allow_wildcards) {
  if (input.empty()) {
    return absl::InvalidArgumentError("Keyexpr must not be empty");
  }
  if (input.front() == '/') {
    return absl::InvalidArgumentError("Keyexpr must not start with /");
  }
  if (input.back() == '/') {
    return absl::InvalidArgumentError("Keyexpr must not end with /");
  }

  size_t start = 0;
  while (start <= input.size()) {
    const size_t slash = input.find('/', start);
    const size_t end =
        (slash == absl::string_view::npos) ? input.size() : slash;
    if (absl::Status status = ValidateZenohSegment(
            input.substr(start, end - start), allow_wildcards);
        !status.ok()) {
      return status;
    }
    if (slash == absl::string_view::npos) {
      break;
    }
    start = slash + 1;
  }
  return absl::OkStatus();
}

}  // namespace

bool RunningUnderTest() {
  return (getenv("TEST_TMPDIR") != nullptr) ||
         (getenv("PORTSERVER_ADDRESS") != nullptr);
}

bool RunningInKubernetes() {
  return getenv("KUBERNETES_SERVICE_HOST") != nullptr;
}

absl::Status ValidZenohKeyexpr(absl::string_view keyexpr) {
  return ValidateZenohKeyInternal(keyexpr, /*allow_wildcards=*/true);
}

absl::Status ValidZenohKey(absl::string_view key) {
  return ValidateZenohKeyInternal(key, /*allow_wildcards=*/false);
}

}  // namespace intrinsic
