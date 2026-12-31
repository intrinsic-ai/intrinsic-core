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
#include <optional>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/match.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"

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

// Returns whether two single-segment Zenoh patterns share at least one
// concrete segment (supporting `*` and `$*` on either side).
bool SegmentPatternsIntersect(absl::string_view a, absl::string_view b) {
  if (a == "*" || a == "$*" || b == "*" || b == "$*") {
    return true;
  }
  const bool a_has_wild = absl::StrContains(a, "$*");
  const bool b_has_wild = absl::StrContains(b, "$*");
  if (!a_has_wild && !b_has_wild) {
    return a == b;
  }
  if (!b_has_wild) {
    return MatchesZenohKeyExprSegment(a, b);
  }
  if (!a_has_wild) {
    return MatchesZenohKeyExprSegment(b, a);
  }
  // Both segments contain at least one `$*`. Any interior literals can be
  // satisfied in an arbitrarily long middle substring, so the two patterns
  // intersect iff their literal prefixes and suffixes are mutually compatible.
  const absl::string_view a_prefix = a.substr(0, a.find("$*"));
  const absl::string_view b_prefix = b.substr(0, b.find("$*"));
  const absl::string_view a_suffix = a.substr(a.rfind("$*") + 2);
  const absl::string_view b_suffix = b.substr(b.rfind("$*") + 2);
  const bool prefixes_compatible = absl::StartsWith(a_prefix, b_prefix) ||
                                   absl::StartsWith(b_prefix, a_prefix);
  const bool suffixes_compatible =
      absl::EndsWith(a_suffix, b_suffix) || absl::EndsWith(b_suffix, a_suffix);
  return prefixes_compatible && suffixes_compatible;
}

}  // namespace

bool RunningUnderTest() {
  return (getenv("TEST_TMPDIR") != nullptr) ||
         (getenv("PORTSERVER_ADDRESS") != nullptr);
}

bool RunningInKubernetes() {
  return getenv("KUBERNETES_SERVICE_HOST") != nullptr;
}

bool MatchesZenohKeyExprSegment(absl::string_view pattern,
                                absl::string_view segment) {
  if (pattern == "*" || pattern == "$*") {
    return true;
  }
  if (!absl::StrContains(pattern, "$*")) {
    return pattern == segment;
  }
  const std::vector<absl::string_view> parts = absl::StrSplit(pattern, "$*");
  if (!absl::StartsWith(segment, parts.front())) {
    return false;
  }
  segment.remove_prefix(parts.front().size());
  if (!absl::EndsWith(segment, parts.back())) {
    return false;
  }
  segment.remove_suffix(parts.back().size());
  for (size_t i = 1; i + 1 < parts.size(); ++i) {
    if (parts[i].empty()) {
      continue;
    }
    const size_t pos = segment.find(parts[i]);
    if (pos == absl::string_view::npos) {
      return false;
    }
    segment.remove_prefix(pos + parts[i].size());
  }
  return true;
}

bool MatchesZenohKeyExprSegments(
    absl::Span<const absl::string_view> pattern_segs,
    absl::Span<const absl::string_view> key_segs) {
  size_t p_idx = 0;
  size_t k_idx = 0;
  std::optional<size_t> wildcard_p;
  size_t wildcard_k = 0;
  while (k_idx < key_segs.size()) {
    if (p_idx < pattern_segs.size() && pattern_segs[p_idx] == "**") {
      wildcard_p = p_idx++;
      wildcard_k = k_idx;
    } else if (p_idx < pattern_segs.size() &&
               MatchesZenohKeyExprSegment(pattern_segs[p_idx],
                                          key_segs[k_idx])) {
      ++p_idx;
      ++k_idx;
    } else if (wildcard_p.has_value()) {
      k_idx = ++wildcard_k;
      p_idx = *wildcard_p + 1;
    } else {
      return false;
    }
  }
  while (p_idx < pattern_segs.size() && pattern_segs[p_idx] == "**") {
    ++p_idx;
  }
  return p_idx == pattern_segs.size();
}

bool ZenohKeyExprSegmentsIntersect(absl::Span<const absl::string_view> a_segs,
                                   absl::Span<const absl::string_view> b_segs) {
  const size_t n = a_segs.size();
  const size_t m = b_segs.size();
  std::vector<bool> prev(m + 1, false);
  std::vector<bool> curr(m + 1, false);
  prev[0] = true;
  for (size_t j = 1; j <= m && b_segs[j - 1] == "**"; ++j) {
    prev[j] = true;
  }
  for (size_t i = 1; i <= n; ++i) {
    curr.assign(m + 1, false);
    if (a_segs[i - 1] == "**") {
      curr[0] = prev[0];
    }
    for (size_t j = 1; j <= m; ++j) {
      if (a_segs[i - 1] == "**" || b_segs[j - 1] == "**") {
        // `**` can match zero segments (advance its own side) or consume one
        // segment from the other side while remaining active.
        curr[j] = prev[j] || curr[j - 1];
      } else {
        curr[j] = prev[j - 1] &&
                  SegmentPatternsIntersect(a_segs[i - 1], b_segs[j - 1]);
      }
    }
    prev.swap(curr);
  }
  return prev[m];
}

absl::Status ValidZenohKeyexpr(absl::string_view keyexpr) {
  return ValidateZenohKeyInternal(keyexpr, /*allow_wildcards=*/true);
}

absl::Status ValidZenohKey(absl::string_view key) {
  return ValidateZenohKeyInternal(key, /*allow_wildcards=*/false);
}

}  // namespace intrinsic
