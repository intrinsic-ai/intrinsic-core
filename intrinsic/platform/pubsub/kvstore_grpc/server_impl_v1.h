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

#ifndef INTRINSIC_PLATFORM_PUBSUB_KVSTORE_GRPC_SERVER_IMPL_V1_H_
#define INTRINSIC_PLATFORM_PUBSUB_KVSTORE_GRPC_SERVER_IMPL_V1_H_

#include <functional>
#include <optional>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "intrinsic/platform/pubsub/kvstore/v1/kvstore.h"
#include "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem.grpc.pb.h"
#include "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem.pb.h"
#include "intrinsic/platform/pubsub/pubsub.h"

namespace intrinsic::kvstore {

class KVStoreServerImplV1 final
    : public intrinsic_proto::kvstore::v1::KVStore::Service {
 public:
  using StoreOpener = std::function<absl::StatusOr<v1::KeyValueStore>(
      const v1::Target&, const v1::OpenOptions&)>;

  KVStoreServerImplV1();
  explicit KVStoreServerImplV1(StoreOpener store_opener);

  KVStoreServerImplV1(const KVStoreServerImplV1&) = delete;
  KVStoreServerImplV1& operator=(const KVStoreServerImplV1&) = delete;

  // Blocks retrying every 500ms until the default store accepts a
  // high-consistency "grpc_kvstore_ready" write, then caches that store.
  absl::Status Init();

  grpc::Status Get(
      grpc::ServerContext* context,
      const intrinsic_proto::kvstore::v1::GetRequest* request,
      intrinsic_proto::kvstore::v1::GetResponse* response) override;

  grpc::Status Set(
      grpc::ServerContext* context,
      const intrinsic_proto::kvstore::v1::SetRequest* request,
      intrinsic_proto::kvstore::v1::SetResponse* response) override;

  grpc::Status Delete(
      grpc::ServerContext* context,
      const intrinsic_proto::kvstore::v1::DeleteRequest* request,
      intrinsic_proto::kvstore::v1::DeleteResponse* response) override;

  grpc::Status List(
      grpc::ServerContext* context,
      const intrinsic_proto::kvstore::v1::ListRequest* request,
      intrinsic_proto::kvstore::v1::ListResponse* response) override;

 private:
  absl::StatusOr<v1::KeyValueStore> GetStore(
      const grpc::ServerContext* context,
      const intrinsic_proto::kvstore::v1::Namespace& ns);
  absl::StatusOr<v1::KeyValueStore> GetKnownStore(
      const grpc::ServerContext* context,
      intrinsic_proto::kvstore::v1::KnownNamespace known_ns);
  absl::StatusOr<v1::KeyValueStore> GetCustomStore(
      const grpc::ServerContext* context, absl::string_view prefix);

  std::optional<PubSub> pubsub_;
  StoreOpener store_opener_;
  absl::Mutex stores_mu_;
  absl::flat_hash_map<intrinsic_proto::kvstore::v1::KnownNamespace,
                      v1::KeyValueStore>
      known_stores_ ABSL_GUARDED_BY(stores_mu_);
};

}  // namespace intrinsic::kvstore

#endif  // INTRINSIC_PLATFORM_PUBSUB_KVSTORE_GRPC_SERVER_IMPL_V1_H_
