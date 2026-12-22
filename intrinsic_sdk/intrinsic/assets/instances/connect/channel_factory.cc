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

#include "intrinsic/assets/instances/connect/channel_factory.h"

#include <memory>
#include <utility>

#include "absl/status/statusor.h"
#include "grpcpp/channel.h"
#include "grpcpp/support/channel_arguments.h"
#include "intrinsic/assets/instances/connect/connect.h"
#include "intrinsic/assets/proto/v1/grpc_connection.pb.h"

namespace intrinsic::assets::instances::connect {

DefaultChannelFactory::DefaultChannelFactory(
    ::grpc::ChannelArguments channel_args)
    : channel_args_(std::move(channel_args)) {}

absl::StatusOr<std::shared_ptr<grpc::Channel>> DefaultChannelFactory::Connect(
    const intrinsic_proto::assets::v1::GrpcConnection& connection) const {
  return ::intrinsic::assets::instances::connect::Connect(connection,
                                                          channel_args_);
}

}  // namespace intrinsic::assets::instances::connect
