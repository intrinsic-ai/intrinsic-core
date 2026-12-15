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

#include "intrinsic/assets/dependencies/channel_factory.h"

#include <memory>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "grpcpp/support/channel_arguments.h"
#include "intrinsic/assets/dependencies/utils.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::assets::dependencies {

absl::StatusOr<std::shared_ptr<grpc::Channel>> ChannelFactory::Connect(
    const intrinsic_proto::assets::v1::ResolvedDependency& dep,
    absl::string_view iface) const {
  INTR_ASSIGN_OR_RETURN(auto channels, ConnectMany(dep, {iface}));
  return std::move(channels[0]);
}

DefaultChannelFactory::DefaultChannelFactory(
    ::grpc::ChannelArguments channel_args)
    : channel_args_(std::move(channel_args)) {}

absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>>
DefaultChannelFactory::ConnectManyImpl(
    const intrinsic_proto::assets::v1::ResolvedDependency& dep,
    absl::Span<const absl::string_view> ifaces) const {
  std::vector<std::shared_ptr<grpc::Channel>> channels(ifaces.size());
  INTR_RETURN_IF_ERROR(
      intrinsic::assets::dependencies::internal::ConnectManyImpl(
          dep, ifaces, channel_args_, absl::MakeSpan(channels)));
  return channels;
}

}  // namespace intrinsic::assets::dependencies
