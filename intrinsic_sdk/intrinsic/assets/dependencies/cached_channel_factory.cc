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

#include "intrinsic/assets/dependencies/cached_channel_factory.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/no_destructor.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "grpcpp/support/channel_arguments.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/dependencies/utils.h"
#include "intrinsic/assets/instances/connect/connect.h"
#include "intrinsic/assets/proto/v1/grpc_connection.pb.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/connect/cc/grpc/channel.h"
#include "intrinsic/util/grpc/generic_channel_cache.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::assets::dependencies {

CachedChannelFactory::CachedChannelFactory(
    ::grpc::ChannelArguments channel_args, size_t max_entries,
    absl::Duration max_idle_duration)
    : channel_args_(std::move(channel_args)),
      max_entries_(max_entries),
      cache_(max_entries, max_idle_duration) {}

CachedChannelFactory::ConnectionKey CachedChannelFactory::MakeConnectionKey(
    const intrinsic_proto::assets::v1::GrpcConnection& connection) {
  std::vector<std::pair<std::string, std::string>> headers;
  headers.reserve(connection.metadata_size());
  for (const auto& metadata : connection.metadata()) {
    headers.emplace_back(metadata.key(), metadata.value());
  }
  // Sort stably by header key so that headers with different keys are compared
  // order-independently, while preserving the relative order of multiple values
  // for the same key (which is significant in gRPC/HTTP2).
  std::stable_sort(
      headers.begin(), headers.end(),
      [](const auto& a, const auto& b) { return a.first < b.first; });
  return {connection.address(), std::move(headers)};
}

absl::StatusOr<std::shared_ptr<grpc::Channel>>
CachedChannelFactory::ConnectOrGetCached(
    const intrinsic_proto::assets::v1::GrpcConnection& connection) const {
  return cache_.GetOrCreate(MakeConnectionKey(connection), [&] {
    return ::intrinsic::assets::instances::connect::Connect(connection,
                                                            channel_args_);
  });
}

absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>>
CachedChannelFactory::ConnectManyImpl(
    const intrinsic_proto::assets::v1::ResolvedDependency& dep,
    absl::Span<const absl::string_view> ifaces) const {
  if (max_entries_ == 0) {
    // With caching disabled, still share one channel across interfaces with
    // identical connection details within this call.
    std::vector<std::shared_ptr<grpc::Channel>> channels(ifaces.size());
    INTR_RETURN_IF_ERROR(internal::ConnectManyImpl(dep, ifaces, channel_args_,
                                                   absl::MakeSpan(channels)));
    return channels;
  }

  std::vector<intrinsic_proto::assets::v1::GrpcConnection> connections;
  connections.reserve(ifaces.size());
  for (absl::string_view iface : ifaces) {
    INTR_ASSIGN_OR_RETURN(
        intrinsic_proto::assets::v1::GrpcConnection connection,
        internal::GetGrpcConnection(dep, iface));
    connections.push_back(std::move(connection));
  }
  std::vector<std::shared_ptr<grpc::Channel>> channels;
  channels.reserve(connections.size());
  for (const auto& connection : connections) {
    INTR_ASSIGN_OR_RETURN(std::shared_ptr<grpc::Channel> channel,
                          ConnectOrGetCached(connection));
    channels.push_back(std::move(channel));
  }
  return channels;
}

void CachedChannelFactory::Remove(
    const intrinsic_proto::assets::v1::ResolvedDependency& dep,
    absl::string_view iface) {
  absl::StatusOr<intrinsic_proto::assets::v1::GrpcConnection> connection =
      internal::GetGrpcConnection(dep, iface);
  if (!connection.ok()) {
    return;
  }
  cache_.Remove(MakeConnectionKey(*connection));
}

size_t CachedChannelFactory::Size() const { return cache_.Size(); }

// LINT.IfChange(shared_cached_channel_factory_unlimited_message_size)
std::shared_ptr<ChannelFactory>
SharedCachedChannelFactoryWithUnlimitedMessageSize() {
  static const absl::NoDestructor<std::shared_ptr<ChannelFactory>> factory(
      std::make_shared<CachedChannelFactory>(
          connect::UnlimitedMessageSizeGrpcChannelArgs()));
  return *factory;
}
// LINT.ThenChange(
//    //intrinsic_control/intrinsic/icon/equipment/resolved_dependency_utils.cc:icon_channel_args,
//    //intrinsic_motion_planning/intrinsic/motion_planning/service/motion_planner_service_asset_utils.cc:motion_planner_channel_args
// )

}  // namespace intrinsic::assets::dependencies
