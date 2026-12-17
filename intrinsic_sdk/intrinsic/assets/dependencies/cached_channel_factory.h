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

#ifndef INTRINSIC_ASSETS_DEPENDENCIES_CACHED_CHANNEL_FACTORY_H_
#define INTRINSIC_ASSETS_DEPENDENCIES_CACHED_CHANNEL_FACTORY_H_

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "grpcpp/support/channel_arguments.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/grpc_connection.pb.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/util/grpc/generic_channel_cache.h"

namespace intrinsic::assets::dependencies {

// A thread-safe `ChannelFactory` backed by a bounded LRU cache of gRPC channels
// keyed by each resolved gRPC connection's address and metadata headers.
//
// All channels created by a `CachedChannelFactory` instance are configured with
// the `grpc::ChannelArguments` passed at construction time. Underlying HTTP/2
// connections are shared across callers and service stubs whose resolved
// connections have identical address and metadata headers. Evicted or removed
// channels remain valid via `std::shared_ptr<grpc::Channel>` until all active
// callers release their references.
//
// `Connect()` and `ConnectMany()` return the cached channel for each interface,
// or create and cache a new one if absent, idle-expired, or in
// `GRPC_CHANNEL_SHUTDOWN` state. Failed connections are not cached.
class CachedChannelFactory : public ChannelFactory {
 public:
  static constexpr size_t kDefaultMaxEntries = 64;
  static constexpr absl::Duration kDefaultMaxIdleDuration = absl::Minutes(5);

  // Constructs a factory that configures every channel with `channel_args`,
  // holds at most `max_entries` cached channels, and lazily evicts idle entries
  // after `max_idle_duration` on cache operations. Passing
  // `absl::InfiniteDuration()` (or a negative duration) disables idle
  // expiration; `max_entries == 0` disables caching.
  explicit CachedChannelFactory(
      ::grpc::ChannelArguments channel_args = ::grpc::ChannelArguments(),
      size_t max_entries = kDefaultMaxEntries,
      absl::Duration max_idle_duration = kDefaultMaxIdleDuration);

  CachedChannelFactory(const CachedChannelFactory&) = delete;
  CachedChannelFactory& operator=(const CachedChannelFactory&) = delete;
  CachedChannelFactory(CachedChannelFactory&&) = delete;
  CachedChannelFactory& operator=(CachedChannelFactory&&) = delete;

  // Removes any cached entry matching `iface` in `dep`. Active `shared_ptr`
  // references already returned by `Connect()` / `ConnectMany()` remain valid.
  // No-op if `iface` is not present or not cached.
  void Remove(const intrinsic_proto::assets::v1::ResolvedDependency& dep,
              absl::string_view iface);

  // Purges idle-expired entries and returns the current number of entries in
  // the cache.
  size_t Size() const;

 protected:
  absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>> ConnectManyImpl(
      const intrinsic_proto::assets::v1::ResolvedDependency& dep,
      absl::Span<const absl::string_view> ifaces) const override;

 private:
  using ConnectionKey =
      std::pair<std::string, std::vector<std::pair<std::string, std::string>>>;

  // Builds a canonical cache key from `connection`'s address and metadata
  // headers.
  static ConnectionKey MakeConnectionKey(
      const intrinsic_proto::assets::v1::GrpcConnection& connection);

  // Returns the cached channel for `connection`, or creates and caches a new
  // one.
  absl::StatusOr<std::shared_ptr<grpc::Channel>> ConnectOrGetCached(
      const intrinsic_proto::assets::v1::GrpcConnection& connection) const;

  const ::grpc::ChannelArguments channel_args_;
  const size_t max_entries_;
  mutable ::intrinsic::internal::GenericChannelCache<
      ConnectionKey, std::shared_ptr<grpc::Channel>>
      cache_;
};

// Returns a process-wide `CachedChannelFactory` configured with
// `connect::UnlimitedMessageSizeGrpcChannelArgs()`, outliving individual
// callers (such as skill instances) so repeated invocations reuse gRPC
// channels.
std::shared_ptr<ChannelFactory>
SharedCachedChannelFactoryWithUnlimitedMessageSize();

}  // namespace intrinsic::assets::dependencies

#endif  // INTRINSIC_ASSETS_DEPENDENCIES_CACHED_CHANNEL_FACTORY_H_
