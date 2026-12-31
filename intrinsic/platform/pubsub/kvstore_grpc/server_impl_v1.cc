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

#include "intrinsic/platform/pubsub/kvstore_grpc/server_impl_v1.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_factory.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic/platform/pubsub/kvstore/v1/kvstore.h"
#include "intrinsic/platform/pubsub/kvstore_grpc/metrics.h"
#include "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_common.pb.h"
#include "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem.pb.h"
#include "intrinsic/platform/pubsub/pubsub.h"

namespace intrinsic::kvstore {

using ::intrinsic_proto::kvstore::v1::Consistency;
using ::intrinsic_proto::kvstore::v1::DeleteRequest;
using ::intrinsic_proto::kvstore::v1::DeleteResponse;
using ::intrinsic_proto::kvstore::v1::GetRequest;
using ::intrinsic_proto::kvstore::v1::GetResponse;
using ::intrinsic_proto::kvstore::v1::KnownNamespace;
using ::intrinsic_proto::kvstore::v1::ListRequest;
using ::intrinsic_proto::kvstore::v1::ListResponse;
using ::intrinsic_proto::kvstore::v1::Namespace;
using ::intrinsic_proto::kvstore::v1::SetRequest;
using ::intrinsic_proto::kvstore::v1::SetResponse;

namespace {

constexpr absl::string_view kInterIpcKvPrefix = "interipc_kv";

// Enforces strict allowlist `^[a-zA-Z0-9][a-zA-Z0-9_/-]*$` with no empty
// segments or trailing '/'.
absl::Status ValidateCustomPrefix(absl::string_view prefix) {
  if (prefix.empty()) {
    return absl::InvalidArgumentError("custom_prefix must not be empty");
  }
  if (!absl::ascii_isalnum(static_cast<unsigned char>(prefix.front()))) {
    return absl::InvalidArgumentError(
        absl::StrCat("custom_prefix '", prefix,
                     "' must start with an ASCII alphanumeric character"));
  }
  if (prefix.back() == '/') {
    return absl::InvalidArgumentError(
        absl::StrCat("custom_prefix '", prefix, "' must not end with '/'"));
  }
  if (absl::StrContains(prefix, "//")) {
    return absl::InvalidArgumentError(absl::StrCat(
        "custom_prefix '", prefix, "' must not contain empty segments"));
  }
  for (char c : prefix) {
    const auto uc = static_cast<unsigned char>(c);
    if (!absl::ascii_isalnum(uc) && c != '_' && c != '/' && c != '-') {
      return absl::InvalidArgumentError(absl::StrCat(
          "custom_prefix '", prefix, "' contains disallowed character '",
          absl::string_view(&c, 1), "'"));
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<v1::Target> TargetForKnownNamespace(KnownNamespace known_ns) {
  switch (known_ns) {
    case KnownNamespace::KNOWN_NAMESPACE_UNSPECIFIED:
    case KnownNamespace::KNOWN_NAMESPACE_DEFAULT:
      return v1::Local();
    case KnownNamespace::KNOWN_NAMESPACE_WORKCELL_REPLICATED:
      return v1::WorkcellReplicated();
    case KnownNamespace::KNOWN_NAMESPACE_GLOBAL_REPLICATED:
      return v1::GlobalReplicated();
    case KnownNamespace::KNOWN_NAMESPACE_INTERIPC_KV:
      return v1::Custom(kInterIpcKvPrefix);
    default:
      return absl::InvalidArgumentError(absl::StrCat(
          "Unsupported known_namespace: ", static_cast<int>(known_ns)));
  }
}

bool PopulateSizeMetadataAndCheckOmit(int64_t value_size,
                                      std::optional<int64_t> threshold,
                                      GetResponse* response) {
  const bool exceeds_threshold =
      threshold.has_value() && (value_size > *threshold);
  response->set_value_size_bytes(value_size);
  response->set_value_size_exceeds_threshold(exceeds_threshold);
  return threshold.has_value() && (*threshold == 0 || exceeds_threshold);
}

// Returns the remaining RPC deadline budget (or `std::nullopt` when the client
// set no deadline), or an error if the RPC is already cancelled or expired.
absl::StatusOr<std::optional<absl::Duration>> RemainingRpcDeadline(
    const grpc::ServerContext* context) {
  if (context == nullptr) {
    return std::nullopt;
  }
  std::optional<absl::Duration> remaining;
  if (const std::chrono::system_clock::time_point deadline =
          context->deadline();
      deadline != std::chrono::system_clock::time_point::max()) {
    remaining = absl::FromChrono(deadline - std::chrono::system_clock::now());
    if (*remaining <= absl::ZeroDuration()) {
      return absl::DeadlineExceededError("RPC deadline exceeded");
    }
  }
  if (context->IsCancelled()) {
    return absl::CancelledError("RPC cancelled by client");
  }
  return remaining;
}

absl::StatusOr<absl::Duration> ClampTimeout(const grpc::ServerContext* context,
                                            absl::Duration default_timeout) {
  absl::StatusOr<std::optional<absl::Duration>> remaining =
      RemainingRpcDeadline(context);
  if (!remaining.ok()) {
    return remaining.status();
  }
  if (remaining->has_value()) {
    return std::min(default_timeout, **remaining);
  }
  return default_timeout;
}

}  // namespace

KVStoreServerImplV1::KVStoreServerImplV1()
    : pubsub_(std::in_place),
      store_opener_(
          [this](const v1::Target& target, const v1::OpenOptions& options) {
            return v1::Open(*pubsub_, target, options);
          }) {}

KVStoreServerImplV1::KVStoreServerImplV1(StoreOpener store_opener)
    : store_opener_(std::move(store_opener)) {}

absl::Status KVStoreServerImplV1::Init() {
  // Wait for the default kvstore to be ready and cache it immediately.
  while (true) {
    absl::StatusOr<v1::KeyValueStore> kvstore =
        store_opener_(v1::Local(), v1::OpenOptions{});
    absl::Status status = kvstore.status();
    if (kvstore.ok()) {
      status = kvstore->SetProto(
          "grpc_kvstore_ready", google::protobuf::Any(),
          {.verification = v1::WriteVerification::HighConsistency()});
      if (status.ok()) {
        absl::MutexLock lock(&stores_mu_);
        known_stores_.insert_or_assign(KnownNamespace::KNOWN_NAMESPACE_DEFAULT,
                                       *std::move(kvstore));
        break;
      }
    }

    LOG(INFO) << "Waiting for v1 kvstore to be ready: " << status;
    absl::SleepFor(absl::Milliseconds(500));
  }
  return absl::OkStatus();
}

absl::StatusOr<v1::KeyValueStore> KVStoreServerImplV1::GetKnownStore(
    const grpc::ServerContext* context, KnownNamespace known_ns) {
  if (known_ns == KnownNamespace::KNOWN_NAMESPACE_UNSPECIFIED) {
    known_ns = KnownNamespace::KNOWN_NAMESPACE_DEFAULT;
  }

  {
    absl::MutexLock lock(&stores_mu_);
    if (auto it = known_stores_.find(known_ns); it != known_stores_.end()) {
      return it->second;
    }
  }

  absl::StatusOr<v1::Target> target = TargetForKnownNamespace(known_ns);
  if (!target.ok()) {
    return target.status();
  }

  absl::StatusOr<absl::Duration> lookup_timeout =
      ClampTimeout(context, v1::kDefaultGetTimeout);
  if (!lookup_timeout.ok()) {
    return lookup_timeout.status();
  }

  absl::StatusOr<v1::KeyValueStore> opened =
      store_opener_(*target, {.workcell_lookup_timeout = *lookup_timeout});
  if (!opened.ok()) {
    return opened.status();
  }

  absl::MutexLock lock(&stores_mu_);
  auto [it, inserted] = known_stores_.try_emplace(known_ns, *std::move(opened));
  return it->second;
}

absl::StatusOr<v1::KeyValueStore> KVStoreServerImplV1::GetCustomStore(
    const grpc::ServerContext* context, absl::string_view prefix) {
  absl::Status status = ValidateCustomPrefix(prefix);
  if (!status.ok()) {
    return status;
  }
  absl::StatusOr<absl::Duration> lookup_timeout =
      ClampTimeout(context, v1::kDefaultGetTimeout);
  if (!lookup_timeout.ok()) {
    return lookup_timeout.status();
  }
  return store_opener_(v1::Custom(prefix),
                       {.workcell_lookup_timeout = *lookup_timeout});
}

absl::StatusOr<v1::KeyValueStore> KVStoreServerImplV1::GetStore(
    const grpc::ServerContext* context, const Namespace& ns) {
  if (absl::StatusOr<std::optional<absl::Duration>> remaining =
          RemainingRpcDeadline(context);
      !remaining.ok()) {
    return remaining.status();
  }
  switch (ns.namespace_case()) {
    case Namespace::NAMESPACE_NOT_SET:
      return GetKnownStore(context, KnownNamespace::KNOWN_NAMESPACE_DEFAULT);
    case Namespace::kKnownNamespace:
      return GetKnownStore(context, ns.known_namespace());
    case Namespace::kCustomPrefix:
      return GetCustomStore(context, ns.custom_prefix());
  }
  return absl::InvalidArgumentError("Unsupported namespace specification");
}

grpc::Status KVStoreServerImplV1::Get(grpc::ServerContext* context,
                                      const GetRequest* request,
                                      GetResponse* response) {
  GetMetricsScope scope;
  LOG(INFO) << "v1 Getting key: " << request->key();

  std::optional<int64_t> threshold;
  if (request->has_payload_size_threshold_bytes()) {
    threshold = request->payload_size_threshold_bytes();
    if (*threshold < 0) {
      return scope.CaptureAndReturnGrpcStatus(absl::InvalidArgumentError(
          "payload_size_threshold_bytes must be non-negative"));
    }
  }

  absl::StatusOr<v1::KeyValueStore> store =
      GetStore(context, request->namespace_());
  if (!store.ok()) {
    return scope.CaptureAndReturnGrpcStatus(store.status());
  }

  absl::StatusOr<absl::Duration> any_timeout =
      ClampTimeout(context, v1::kDefaultGetTimeout);
  if (!any_timeout.ok()) {
    return scope.CaptureAndReturnGrpcStatus(any_timeout.status());
  }
  absl::StatusOr<google::protobuf::Any> any_result =
      store->GetProto<google::protobuf::Any>(request->key(),
                                             {.timeout = *any_timeout});
  if (any_result.ok()) {
    const int64_t value_size = static_cast<int64_t>(any_result->ByteSizeLong());
    if (PopulateSizeMetadataAndCheckOmit(value_size, threshold, response)) {
      response->mutable_any_value()->set_type_url(any_result->type_url());
    } else {
      *response->mutable_any_value() = *std::move(any_result);
    }
    return scope.CaptureAndReturnGrpcStatus(absl::OkStatus());
  }

  if (!absl::IsInvalidArgument(any_result.status())) {
    return scope.CaptureAndReturnGrpcStatus(any_result.status());
  }

  absl::StatusOr<absl::Duration> raw_timeout =
      ClampTimeout(context, v1::kDefaultGetTimeout);
  if (!raw_timeout.ok()) {
    return scope.CaptureAndReturnGrpcStatus(raw_timeout.status());
  }
  absl::StatusOr<ImmutableBuffer> raw_result =
      store->GetRaw(request->key(), {.timeout = *raw_timeout});
  if (!raw_result.ok()) {
    return scope.CaptureAndReturnGrpcStatus(raw_result.status());
  }

  const int64_t value_size = static_cast<int64_t>(raw_result->size());
  if (PopulateSizeMetadataAndCheckOmit(value_size, threshold, response)) {
    response->set_bytes_value("");
  } else {
    response->set_bytes_value(reinterpret_cast<const char*>(raw_result->data()),
                              raw_result->size());
  }
  return scope.CaptureAndReturnGrpcStatus(absl::OkStatus());
}

grpc::Status KVStoreServerImplV1::Set(grpc::ServerContext* context,
                                      const SetRequest* request,
                                      SetResponse* response) {
  bool high_consistency = true;
  switch (request->consistency()) {
    case Consistency::CONSISTENCY_UNSPECIFIED:
    case Consistency::CONSISTENCY_HIGH:
      high_consistency = true;
      break;
    case Consistency::CONSISTENCY_BEST_EFFORT:
      high_consistency = false;
      break;
    default: {
      SetMetricsScope scope(/*high_consistency_val=*/false);
      return scope.CaptureAndReturnGrpcStatus(absl::InvalidArgumentError(
          absl::StrCat("Unsupported consistency: ",
                       static_cast<int>(request->consistency()))));
    }
  }

  SetMetricsScope scope(high_consistency);

  absl::StatusOr<v1::KeyValueStore> store =
      GetStore(context, request->namespace_());
  if (!store.ok()) {
    return scope.CaptureAndReturnGrpcStatus(store.status());
  }

  v1::SetOptions set_options;
  if (high_consistency) {
    absl::StatusOr<absl::Duration> verification_timeout =
        ClampTimeout(context, v1::kDefaultVerificationTimeout);
    if (!verification_timeout.ok()) {
      return scope.CaptureAndReturnGrpcStatus(verification_timeout.status());
    }
    set_options.verification =
        v1::WriteVerification::HighConsistency(*verification_timeout);
  } else {
    if (absl::StatusOr<std::optional<absl::Duration>> remaining =
            RemainingRpcDeadline(context);
        !remaining.ok()) {
      return scope.CaptureAndReturnGrpcStatus(remaining.status());
    }
    set_options.verification = v1::WriteVerification::Unverified();
  }

  switch (request->value_case()) {
    case SetRequest::kAnyValue: {
      const int64_t payload_size =
          static_cast<int64_t>(request->any_value().ByteSizeLong());
      scope.RecordPayloadSize(payload_size);
      LOG(INFO) << "v1 Setting Any key: " << request->key()
                << (high_consistency ? " with high consistency" : "")
                << ", payload size: " << payload_size << " bytes";
      return scope.CaptureAndReturnGrpcStatus(
          store->SetProto(request->key(), request->any_value(), set_options));
    }
    case SetRequest::kBytesValue: {
      const std::string& bytes = request->bytes_value();
      const int64_t payload_size = static_cast<int64_t>(bytes.size());
      scope.RecordPayloadSize(payload_size);
      LOG(INFO) << "v1 Setting raw bytes key: " << request->key()
                << (high_consistency ? " with high consistency" : "")
                << ", payload size: " << payload_size << " bytes";
      absl::StatusOr<ImmutableBuffer> buffer =
          CopyToImmutableBuffer(bytes.data(), bytes.size());
      if (!buffer.ok()) {
        return scope.CaptureAndReturnGrpcStatus(buffer.status());
      }
      return scope.CaptureAndReturnGrpcStatus(
          store->SetRaw(request->key(), *std::move(buffer), set_options));
    }
    case SetRequest::VALUE_NOT_SET:
      return scope.CaptureAndReturnGrpcStatus(absl::InvalidArgumentError(
          "SetRequest must set either any_value or bytes_value"));
  }
  return scope.CaptureAndReturnGrpcStatus(
      absl::InvalidArgumentError("Unsupported value type in SetRequest"));
}

grpc::Status KVStoreServerImplV1::Delete(grpc::ServerContext* context,
                                         const DeleteRequest* request,
                                         DeleteResponse* response) {
  DeleteMetricsScope scope;
  absl::StatusOr<v1::KeyValueStore> store =
      GetStore(context, request->namespace_());
  if (!store.ok()) {
    return scope.CaptureAndReturnGrpcStatus(store.status());
  }
  if (absl::StatusOr<std::optional<absl::Duration>> remaining =
          RemainingRpcDeadline(context);
      !remaining.ok()) {
    return scope.CaptureAndReturnGrpcStatus(remaining.status());
  }
  return scope.CaptureAndReturnGrpcStatus(store->Delete(request->key()));
}

grpc::Status KVStoreServerImplV1::List(grpc::ServerContext* context,
                                       const ListRequest* request,
                                       ListResponse* response) {
  ListMetricsScope scope;
  absl::StatusOr<v1::KeyValueStore> store =
      GetStore(context, request->namespace_());
  if (!store.ok()) {
    return scope.CaptureAndReturnGrpcStatus(store.status());
  }
  absl::StatusOr<absl::Duration> list_timeout =
      ClampTimeout(context, v1::kDefaultGetTimeout);
  if (!list_timeout.ok()) {
    return scope.CaptureAndReturnGrpcStatus(list_timeout.status());
  }
  const absl::string_view key_expr =
      request->key_expr().empty() ? absl::string_view("**")
                                  : absl::string_view(request->key_expr());
  absl::StatusOr<std::vector<std::string>> keys =
      store->ListKeys(key_expr, {.timeout = *list_timeout});
  if (!keys.ok()) {
    return scope.CaptureAndReturnGrpcStatus(keys.status());
  }
  response->mutable_keys()->Add(keys->begin(), keys->end());
  return scope.CaptureAndReturnGrpcStatus(absl::OkStatus());
}

}  // namespace intrinsic::kvstore
