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

#include "intrinsic/util/grpc/channel_cache.h"

#include <cstddef>
#include <memory>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "grpcpp/channel.h"
#include "intrinsic/util/grpc/channel.h"
#include "intrinsic/util/grpc/connection_params.h"
#include "intrinsic/util/grpc/generic_channel_cache.h"

namespace intrinsic {
namespace {

struct WrappedGrpcChannelGetter {
  // Returns the underlying `grpc::Channel*` from an `intrinsic::Channel` so
  // `GenericChannelCache` can check for `GRPC_CHANNEL_SHUTDOWN`.
  grpc::Channel* operator()(const std::shared_ptr<Channel>& channel) const {
    return channel != nullptr ? channel->GetChannel().get() : nullptr;
  }
};

}  // namespace

struct ChannelCache::Impl {
  Impl(size_t max_entries, absl::Duration max_idle_duration)
      : cache(max_entries, max_idle_duration) {}

  internal::GenericChannelCache<ConnectionParams, std::shared_ptr<Channel>,
                                WrappedGrpcChannelGetter>
      cache;
};

ChannelCache::ChannelCache(size_t max_entries, absl::Duration max_idle_duration)
    : impl_(std::make_unique<Impl>(max_entries, max_idle_duration)) {}

ChannelCache::~ChannelCache() = default;

absl::StatusOr<std::shared_ptr<Channel>> ChannelCache::Get(
    const ConnectionParams& connection_params, absl::Duration timeout) {
  return impl_->cache.GetOrCreate(connection_params, [&] {
    return Channel::MakeFromAddress(connection_params, timeout);
  });
}

void ChannelCache::Remove(const ConnectionParams& connection_params) {
  impl_->cache.Remove(connection_params);
}

size_t ChannelCache::Size() const { return impl_->cache.Size(); }

}  // namespace intrinsic
