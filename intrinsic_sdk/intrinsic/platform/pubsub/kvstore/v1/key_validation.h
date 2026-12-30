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

#ifndef INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KEY_VALIDATION_H_
#define INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KEY_VALIDATION_H_

#include <optional>
#include <string>

#include "absl/base/attributes.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"

namespace intrinsic::kvstore::v1::internal {

inline constexpr absl::string_view kLocalStorePrefix = "kv_store";
inline constexpr absl::string_view kReplicationStorePrefix = "kv_store_repl";
inline constexpr absl::string_view kGlobalReplicationNamespace = "global";
inline constexpr absl::string_view kWorkcellInfoKey = "workcell_info";

// Validates a concrete single key: non-empty valid UTF-8 without C0/DEL/C1
// control characters, no leading/trailing '/' or empty segments, no '.'/'..'
// or '@'-prefixed segments, no forbidden/wildcard characters (*, $, ?, #, [,
// ]), and no built-in or `store_prefix` double-prefixing.
absl::Status ValidateKey(absl::string_view key, absl::string_view store_prefix);

// Validates a wildcard key expression using the `ValidateKey` path rules,
// allowing only canonical `*`, `**`, and in-segment `$*` wildcards.
absl::Status ValidateKeyExpr(absl::string_view keyexpr,
                             absl::string_view store_prefix);

// Validates a single-segment workcell replication namespace: non-empty valid
// UTF-8 without control characters, no slashes/wildcards/forbidden characters,
// not '.', '..', '@'-prefixed, or "global".
absl::Status ValidateWorkcellName(absl::string_view workcell_name);

// Validates a custom store prefix using the `ValidateKey` path rules and
// rejects built-in "kv_store"/"kv_store_repl" and reserved pubsub
// "in"/"interipc_ps" first segments with actionable guidance.
absl::Status ValidateCustomPrefix(absl::string_view prefix);

// Parses a runtime StorageLocation::store() value into a canonical backing
// store prefix ("kv_store", "kv_store_repl/global", "kv_store_repl/<cell>", or
// a valid custom prefix).
absl::StatusOr<std::string> ResolveStoreNamePrefix(
    absl::string_view store_name);

// Joins `store_prefix` and `key_or_expr` with a single '/' delimiter.
std::string JoinStorePrefix(absl::string_view store_prefix,
                            absl::string_view key_or_expr);

// Strips "<store_prefix>/" from `full_key`, returning std::nullopt if
// `store_prefix` is empty or `full_key` does not start with "<store_prefix>/"
// followed by at least one character.
std::optional<absl::string_view> StripStorePrefix(
    absl::string_view full_key ABSL_ATTRIBUTE_LIFETIME_BOUND,
    absl::string_view store_prefix);

}  // namespace intrinsic::kvstore::v1::internal

#endif  // INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KEY_VALIDATION_H_
