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

#ifndef INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_VALIDATION_H_
#define INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_VALIDATION_H_

#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"

namespace intrinsic::kvstore::v1 {

// Validates a concrete unprefixed kvstore/v1 key: non-empty valid UTF-8
// without C0/DEL/C1 control characters, no leading/trailing '/' or empty
// segments, no '.', '..', or '@'-prefixed segments, no forbidden/wildcard
// characters (*, $, ?, #, [, ]), and no built-in store prefix ("kv_store" or
// "kv_store_repl"). Returns `absl::InvalidArgumentError` on invalid input. To
// also reject double-prefixing against a specific custom store name, call
// `ValidateStorageLocation()`.
absl::Status ValidateKey(absl::string_view key);

// Validates an unprefixed kvstore/v1 wildcard key expression using the
// `ValidateKey()` path rules, rejecting forbidden selector characters
// (?, #, [, ]), allowing only canonical '*', '**', and in-segment '$*'
// wildcards, and rejecting built-in store prefixes ("kv_store",
// "kv_store_repl"). Returns `absl::InvalidArgumentError` on invalid input.
// Custom-store double-prefixing is not checked here (unlike `ValidateKey()`,
// `ValidateStorageLocation()` rejects wildcards); `KeyValueStore`
// key-expression methods enforce it internally against their store prefix.
absl::Status ValidateKeyExpr(absl::string_view key_expr);

// Validates a single-segment workcell replication namespace: non-empty valid
// UTF-8 without control characters, no slashes or forbidden/wildcard
// characters, and not '.', '..', '@'-prefixed, or "global". Returns
// `absl::InvalidArgumentError` on invalid input.
absl::Status ValidateWorkcellName(absl::string_view workcell_name);

// Validates a custom store prefix using the concrete `ValidateKey()` rules
// (including rejecting forbidden/wildcard characters), rejecting built-in
// "kv_store"/"kv_store_repl" and reserved pubsub "in"/"interipc_ps" root
// segments. Returns `absl::InvalidArgumentError` on invalid input.
absl::Status ValidateCustomPrefix(absl::string_view prefix);

// Validates and normalizes a `StorageLocation::store()` value into its
// canonical backing store prefix ("" or "kv_store" -> "kv_store",
// "kv_store_repl/global", "kv_store_repl/<workcell>", or a valid custom
// prefix). Returns `absl::InvalidArgumentError` on invalid input.
absl::StatusOr<std::string> ResolveStoreName(absl::string_view store_name);

// Validates `location.store()` via `ResolveStoreName()` and `location.key()`
// against the resolved backing store prefix, rejecting both built-in and
// custom-store double-prefixing. Matches the validation rules enforced by
// `KeyValueStore::MakeStorageLocation()` and `Open(..., FromStoreName(...))`.
// Returns `absl::InvalidArgumentError` on invalid input.
absl::Status ValidateStorageLocation(
    const intrinsic_proto::kvstore::StorageLocation& location);

}  // namespace intrinsic::kvstore::v1

#endif  // INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_VALIDATION_H_
