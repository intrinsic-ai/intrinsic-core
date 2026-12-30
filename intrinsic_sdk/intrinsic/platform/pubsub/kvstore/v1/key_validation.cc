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

#include "intrinsic/platform/pubsub/kvstore/v1/key_validation.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"

namespace intrinsic::kvstore::v1::internal {
namespace {

constexpr absl::string_view kForbiddenKeyChars = "*$?#[]";
constexpr absl::string_view kForbiddenKeyExprChars = "?#[]";
constexpr absl::string_view kInTopicPrefix = "in";
constexpr absl::string_view kInterIpcPubSubPrefix = "interipc_ps";

absl::string_view FirstSegment(
    absl::string_view path ABSL_ATTRIBUTE_LIFETIME_BOUND) {
  const size_t slash = path.find('/');
  return slash == absl::string_view::npos ? path : path.substr(0, slash);
}

bool HasReservedOrStorePrefix(absl::string_view input,
                              absl::string_view store_prefix) {
  const absl::string_view first = FirstSegment(input);
  if (first == kLocalStorePrefix || first == kReplicationStorePrefix) {
    return true;
  }
  if (!store_prefix.empty() &&
      (input == store_prefix || (absl::StartsWith(input, store_prefix) &&
                                 input.size() > store_prefix.size() &&
                                 input[store_prefix.size()] == '/'))) {
    return true;
  }
  return false;
}

size_t ExpectedUtf8Width(uint8_t b0) {
  if (b0 <= 0x7F) return 1;
  if (b0 < 0xC2) return 0;
  if (b0 <= 0xDF) return 2;
  if (b0 <= 0xEF) return 3;
  if (b0 <= 0xF4) return 4;
  return 0;
}

bool HasContinuationBytes(absl::string_view value, size_t start, size_t count) {
  if (start + count > value.size()) {
    return false;
  }
  for (size_t i = 0; i < count; ++i) {
    if ((static_cast<uint8_t>(value[start + i]) & 0xC0) != 0x80) {
      return false;
    }
  }
  return true;
}

bool IsValidMultiBytePrefix(uint8_t b0, uint8_t b1, size_t width) {
  switch (width) {
    case 2:
      return !(b0 == 0xC2 && b1 <= 0x9F);  // Reject C1 U+0080..U+009F.
    case 3:
      if (b0 == 0xE0) return b1 >= 0xA0;  // Overlong encoding.
      if (b0 == 0xED) return b1 <= 0x9F;  // UTF-16 surrogate U+D800..U+DFFF.
      return true;
    case 4:
      if (b0 == 0xF0) return b1 >= 0x90;  // Overlong encoding.
      if (b0 == 0xF4) return b1 <= 0x8F;  // Out of Unicode range (> U+10FFFF).
      return true;
    default:
      return false;
  }
}

// Returns the byte length (1..4) of a valid non-control UTF-8 code point at
// `value[pos]`, or 0 on malformed UTF-8 or C0/DEL/C1 control characters.
size_t ValidNonControlUtf8CharLen(absl::string_view value, size_t pos) {
  const auto b0 = static_cast<uint8_t>(value[pos]);
  const size_t width = ExpectedUtf8Width(b0);
  if (width == 0) {
    return 0;
  }
  if (width == 1) {
    return (b0 < 0x20 || b0 == 0x7F) ? 0 : 1;
  }
  if (!HasContinuationBytes(value, pos + 1, width - 1)) {
    return 0;
  }
  const auto b1 = static_cast<uint8_t>(value[pos + 1]);
  return IsValidMultiBytePrefix(b0, b1, width) ? width : 0;
}

bool ContainsInvalidUtf8OrControlChar(absl::string_view value) {
  for (size_t i = 0; i < value.size();) {
    const size_t char_len = ValidNonControlUtf8CharLen(value, i);
    if (char_len == 0) {
      return true;
    }
    i += char_len;
  }
  return false;
}

absl::Status ValidateSegmentNavigationAndAdminPrefix(absl::string_view segment,
                                                     absl::string_view label) {
  if (segment == "." || segment == "..") {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not contain '.' or '..' segments"));
  }
  if (absl::StartsWith(segment, "@")) {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not contain segments starting with '@'"));
  }
  return absl::OkStatus();
}

absl::Status ValidatePathStructure(absl::string_view path,
                                   absl::string_view label) {
  if (path.empty()) {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not be empty"));
  }
  if (ContainsInvalidUtf8OrControlChar(path)) {
    return absl::InvalidArgumentError(absl::StrCat(
        label, " must be valid UTF-8 without NUL or control characters"));
  }
  if (absl::StartsWith(path, "/")) {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not start with '/'"));
  }
  if (absl::EndsWith(path, "/")) {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not end with '/'"));
  }
  if (absl::StrContains(path, "//")) {
    return absl::InvalidArgumentError(
        absl::StrCat(label, " must not contain empty segments"));
  }
  for (absl::string_view segment : absl::StrSplit(path, '/')) {
    if (absl::Status status =
            ValidateSegmentNavigationAndAdminPrefix(segment, label);
        !status.ok()) {
      return status;
    }
  }
  return absl::OkStatus();
}

absl::Status ValidateConcreteSegmentChars(absl::string_view value,
                                          absl::string_view label) {
  if (value.find_first_of(kForbiddenKeyChars) != absl::string_view::npos) {
    return absl::InvalidArgumentError(absl::StrCat(
        label, " '", value,
        "' contains forbidden or wildcard characters (*, $, ?, #, [, ])"));
  }
  return absl::OkStatus();
}

absl::Status ValidateKeyExprSegment(absl::string_view segment,
                                    absl::string_view keyexpr) {
  if (segment == "*" || segment == "**") {
    return absl::OkStatus();
  }
  if (segment == "$*") {
    return absl::InvalidArgumentError(absl::StrCat(
        "Key expression '", keyexpr,
        "' contains non-canonical standalone '$*' (use '*' instead)"));
  }
  if (absl::StrContains(segment, "$*$*")) {
    return absl::InvalidArgumentError(
        absl::StrCat("Key expression '", keyexpr,
                     "' contains non-canonical adjacent '$*$*' in segment '",
                     segment, "' (use a single '$*')"));
  }
  // Within a segment, Zenoh only allows wildcarding via `$*` chunks, never
  // bare `*` or bare `$`.
  for (size_t i = 0; i < segment.size(); ++i) {
    if (segment[i] == '$') {
      if (i + 1 >= segment.size() || segment[i + 1] != '*') {
        return absl::InvalidArgumentError(
            absl::StrCat("Key expression '", keyexpr,
                         "' contains invalid '$' outside '$*'"));
      }
      ++i;  // Consume the paired '*'.
    } else if (segment[i] == '*') {
      return absl::InvalidArgumentError(
          absl::StrCat("Key expression '", keyexpr,
                       "' contains invalid '*' inside segment '", segment,
                       "' (use '*', '**', or '$*')"));
    }
  }
  return absl::OkStatus();
}

}  // namespace

absl::Status ValidateKey(absl::string_view key,
                         absl::string_view store_prefix) {
  if (absl::Status status = ValidatePathStructure(key, "Key"); !status.ok()) {
    return status;
  }
  if (absl::Status status = ValidateConcreteSegmentChars(key, "Key");
      !status.ok()) {
    return status;
  }
  if (HasReservedOrStorePrefix(key, store_prefix)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Key '", key,
        "' must not include a KVStore prefix (keys in kvstore/v1 are "
        "unprefixed)"));
  }
  return absl::OkStatus();
}

absl::Status ValidateKeyExpr(absl::string_view keyexpr,
                             absl::string_view store_prefix) {
  if (absl::Status status = ValidatePathStructure(keyexpr, "Key expression");
      !status.ok()) {
    return status;
  }
  if (keyexpr.find_first_of(kForbiddenKeyExprChars) !=
      absl::string_view::npos) {
    return absl::InvalidArgumentError(
        absl::StrCat("Key expression '", keyexpr,
                     "' contains forbidden characters (?, #, [, ])"));
  }
  if (HasReservedOrStorePrefix(keyexpr, store_prefix)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Key expression '", keyexpr,
        "' must not include a KVStore prefix (key expressions in kvstore/v1 "
        "are unprefixed)"));
  }
  absl::string_view prev_segment;
  for (absl::string_view segment : absl::StrSplit(keyexpr, '/')) {
    if (absl::Status status = ValidateKeyExprSegment(segment, keyexpr);
        !status.ok()) {
      return status;
    }
    if (prev_segment == "**" && (segment == "**" || segment == "*")) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Key expression '", keyexpr, "' contains non-canonical '**/", segment,
          "' (use '", (segment == "**" ? "**" : "*/**"), "' instead)"));
    }
    prev_segment = segment;
  }
  return absl::OkStatus();
}

absl::Status ValidateWorkcellName(absl::string_view workcell_name) {
  if (workcell_name.empty()) {
    return absl::InvalidArgumentError("Workcell name must not be empty");
  }
  if (ContainsInvalidUtf8OrControlChar(workcell_name)) {
    return absl::InvalidArgumentError(
        "Workcell name must be valid UTF-8 without NUL or control characters");
  }
  if (absl::StrContains(workcell_name, '/')) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Workcell name '", workcell_name, "' must be a single path segment"));
  }
  if (absl::Status status = ValidateSegmentNavigationAndAdminPrefix(
          workcell_name, "Workcell name");
      !status.ok()) {
    return status;
  }
  if (absl::Status status =
          ValidateConcreteSegmentChars(workcell_name, "Workcell name");
      !status.ok()) {
    return status;
  }
  if (workcell_name == kGlobalReplicationNamespace) {
    return absl::InvalidArgumentError(
        "Workcell name 'global' is reserved; use GlobalReplicated() instead");
  }
  return absl::OkStatus();
}

absl::Status ValidateCustomPrefix(absl::string_view prefix) {
  if (absl::Status status = ValidatePathStructure(prefix, "Custom prefix");
      !status.ok()) {
    return status;
  }
  if (absl::Status status =
          ValidateConcreteSegmentChars(prefix, "Custom prefix");
      !status.ok()) {
    return status;
  }
  const absl::string_view first = FirstSegment(prefix);
  if (first == kLocalStorePrefix || first == kReplicationStorePrefix) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Built-in store prefix '", prefix,
        "' is not allowed in Custom(); use Local(), WorkcellReplicated(), "
        "GlobalReplicated(), or FromStoreName() instead"));
  }
  if (first == kInTopicPrefix || first == kInterIpcPubSubPrefix) {
    return absl::InvalidArgumentError(
        absl::StrCat("Reserved pubsub topic prefix '", prefix,
                     "' is not allowed as a custom KVStore prefix; choose a "
                     "distinct KVStore prefix"));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> ResolveStoreNamePrefix(
    absl::string_view store_name) {
  if (store_name.empty() || store_name == kLocalStorePrefix) {
    return std::string(kLocalStorePrefix);
  }
  if (store_name == kReplicationStorePrefix) {
    return absl::InvalidArgumentError(
        "Bare 'kv_store_repl' is not a valid store name; specify "
        "'kv_store_repl/<workcell>' or 'kv_store_repl/global'");
  }
  if (absl::Status status = ValidatePathStructure(store_name, "Store name");
      !status.ok()) {
    return status;
  }
  const absl::string_view first = FirstSegment(store_name);
  if (first == kLocalStorePrefix) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Local store name '", store_name, "' must not contain sub-paths"));
  }
  if (first == kReplicationStorePrefix) {
    const absl::string_view ns =
        store_name.substr(kReplicationStorePrefix.size() + 1);
    if (ns == kGlobalReplicationNamespace) {
      return absl::StrCat(kReplicationStorePrefix, "/",
                          kGlobalReplicationNamespace);
    }
    if (absl::Status status = ValidateWorkcellName(ns); !status.ok()) {
      return absl::InvalidArgumentError(
          absl::StrCat("Invalid replicated store name '", store_name,
                       "': ", status.message()));
    }
    return std::string(store_name);
  }
  if (absl::Status status = ValidateCustomPrefix(store_name); !status.ok()) {
    return status;
  }
  return std::string(store_name);
}

std::string JoinStorePrefix(absl::string_view store_prefix,
                            absl::string_view key_or_expr) {
  return absl::StrCat(store_prefix, "/", key_or_expr);
}

std::optional<absl::string_view> StripStorePrefix(
    absl::string_view full_key, absl::string_view store_prefix) {
  if (store_prefix.empty() || full_key.size() <= store_prefix.size() + 1 ||
      !absl::StartsWith(full_key, store_prefix) ||
      full_key[store_prefix.size()] != '/') {
    return std::nullopt;
  }
  return full_key.substr(store_prefix.size() + 1);
}

}  // namespace intrinsic::kvstore::v1::internal
