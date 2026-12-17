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

#include "intrinsic/assets/dependencies/fake_channel_factory.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "intrinsic/assets/dependencies/utils.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::assets::dependencies {

intrinsic_proto::assets::v1::ResolvedDependency MakeFakeGrpcResolvedDependency(
    absl::Span<const absl::string_view> ifaces) {
  intrinsic_proto::assets::v1::ResolvedDependency dep;
  for (absl::string_view iface : ifaces) {
    (*dep.mutable_interfaces())[std::string(iface)]
        .mutable_grpc()
        ->mutable_connection();
  }
  return dep;
}

FakeChannelFactory::FakeChannelFactory(
    absl::StatusOr<std::shared_ptr<grpc::Channel>> channel_or_error)
    : FakeChannelFactory(std::move(channel_or_error), Options{}) {}

FakeChannelFactory::FakeChannelFactory(
    absl::StatusOr<std::shared_ptr<grpc::Channel>> channel_or_error,
    Options options)
    : default_channel_or_error_(std::move(channel_or_error)),
      options_(options) {
  if (default_channel_or_error_->ok()) {
    CHECK(**default_channel_or_error_ != nullptr) << "Channel is not set!";
  }
}

FakeChannelFactory::FakeChannelFactory(
    absl::flat_hash_map<std::string,
                        absl::StatusOr<std::shared_ptr<grpc::Channel>>>
        channels_by_interface)
    : FakeChannelFactory(std::move(channels_by_interface), Options{}) {}

FakeChannelFactory::FakeChannelFactory(
    absl::flat_hash_map<std::string,
                        absl::StatusOr<std::shared_ptr<grpc::Channel>>>
        channels_by_interface,
    Options options)
    : channels_by_interface_(std::move(channels_by_interface)),
      options_(options) {
  for (const auto& [iface, channel_or_error] : channels_by_interface_) {
    if (channel_or_error.ok()) {
      CHECK(*channel_or_error != nullptr)
          << "Channel is not set for interface: " << iface;
    }
  }
}

absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>>
FakeChannelFactory::ConnectManyImpl(
    const intrinsic_proto::assets::v1::ResolvedDependency& dep,
    absl::Span<const absl::string_view> ifaces) const {
  if (options_.validate_resolved_dependency) {
    for (absl::string_view iface : ifaces) {
      INTR_RETURN_IF_ERROR(internal::GetGrpcConnection(dep, iface).status());
    }
  }
  std::vector<std::shared_ptr<grpc::Channel>> channels;
  channels.reserve(ifaces.size());
  for (absl::string_view iface : ifaces) {
    if (default_channel_or_error_.has_value()) {
      INTR_ASSIGN_OR_RETURN(std::shared_ptr<grpc::Channel> channel,
                            *default_channel_or_error_);
      channels.push_back(std::move(channel));
      continue;
    }
    const auto it = channels_by_interface_.find(iface);
    if (it == channels_by_interface_.end()) {
      return absl::NotFoundError(absl::StrCat(
          "Interface not configured in FakeChannelFactory: ", iface));
    }
    INTR_ASSIGN_OR_RETURN(std::shared_ptr<grpc::Channel> channel, it->second);
    channels.push_back(std::move(channel));
  }
  return channels;
}

}  // namespace intrinsic::assets::dependencies
