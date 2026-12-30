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

#include "intrinsic/platform/pubsub/kvstore/v1/validation.h"

#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/platform/pubsub/kvstore/v1/key_validation.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"

namespace intrinsic::kvstore::v1 {

using ::intrinsic_proto::kvstore::StorageLocation;

absl::Status ValidateKey(absl::string_view key) {
  return internal::ValidateKey(key, /*store_prefix=*/"");
}

absl::Status ValidateKeyExpr(absl::string_view key_expr) {
  return internal::ValidateKeyExpr(key_expr, /*store_prefix=*/"");
}

absl::Status ValidateWorkcellName(absl::string_view workcell_name) {
  return internal::ValidateWorkcellName(workcell_name);
}

absl::Status ValidateCustomPrefix(absl::string_view prefix) {
  return internal::ValidateCustomPrefix(prefix);
}

absl::StatusOr<std::string> ResolveStoreName(absl::string_view store_name) {
  return internal::ResolveStoreNamePrefix(store_name);
}

absl::Status ValidateStorageLocation(const StorageLocation& location) {
  absl::StatusOr<std::string> store_prefix =
      internal::ResolveStoreNamePrefix(location.store());
  if (!store_prefix.ok()) {
    return store_prefix.status();
  }
  return internal::ValidateKey(location.key(), *store_prefix);
}

}  // namespace intrinsic::kvstore::v1
