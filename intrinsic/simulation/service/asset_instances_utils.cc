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

#include "intrinsic/simulation/service/asset_instances_utils.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "grpcpp/client_context.h"
#include "intrinsic/assets/proto/v1/asset_instances.grpc.pb.h"
#include "intrinsic/assets/proto/v1/asset_instances.pb.h"
#include "intrinsic/assets/proto/v1/grpc_connection.pb.h"
#include "intrinsic/connect/cc/grpc/channel.h"
#include "intrinsic/util/grpc/connection_params.h"
#include "intrinsic/util/status/status_builder.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace simulation {
namespace {

constexpr absl::Duration kAssetInstancesRpcTimeout = absl::Seconds(60);
constexpr std::string_view kResourceInstanceHeader = "x-resource-instance-name";

ConnectionParams ConnectionParamsFromGrpcConnection(
    const intrinsic_proto::assets::v1::GrpcConnection& grpc_conn) {
  ConnectionParams params{.address = grpc_conn.address()};
  for (const auto& metadata : grpc_conn.metadata()) {
    if (metadata.key() == kResourceInstanceHeader) {
      params.header = metadata.key();
      params.instance_name = metadata.value();
      return params;
    }
  }
  if (!grpc_conn.metadata().empty()) {
    params.header = grpc_conn.metadata(0).key();
    params.instance_name = grpc_conn.metadata(0).value();
  }
  return params;
}

}  // namespace

absl::StatusOr<std::vector<AssetConnectionInfo>> GetAssetInstanceConnections(
    std::string_view asset_instances_address,
    absl::Duration grpc_connect_timeout, std::string_view grpc_interface) {
  INTR_ASSIGN_OR_RETURN(auto channel, connect::CreateClientChannel(
                                          asset_instances_address,
                                          absl::Now() + grpc_connect_timeout));
  auto stub =
      intrinsic_proto::assets::v1::AssetInstancesReader::NewStub(channel);
  return GetAssetInstanceConnections(stub.get(), grpc_interface);
}

absl::StatusOr<std::vector<AssetConnectionInfo>> GetAssetInstanceConnections(
    intrinsic_proto::assets::v1::AssetInstancesReader::
        StubInterface* absl_nonnull stub,
    std::string_view grpc_interface) {
  std::vector<AssetConnectionInfo> result;
  size_t total_instances = 0;
  std::string next_page_token;

  do {
    grpc::ClientContext context;
    context.set_deadline(
        absl::ToChronoTime(absl::Now() + kAssetInstancesRpcTimeout));

    intrinsic_proto::assets::v1::ListAssetInstancesRequest request;
    request.set_view(intrinsic_proto::assets::v1::ASSET_INSTANCE_VIEW_DETAIL);
    request.add_strict_filters()->mutable_fulfills()->add_requires_(
        std::string(grpc_interface));
    if (!next_page_token.empty()) {
      request.set_page_token(next_page_token);
    }

    intrinsic_proto::assets::v1::ListAssetInstancesResponse response;
    INTR_RETURN_IF_ERROR(
        ToAbslStatus(stub->ListAssetInstances(&context, request, &response)));

    total_instances += response.asset_instances_size();
    for (const auto& instance : response.asset_instances()) {
      if (instance.details().has_service() &&
          instance.details().service().has_grpc_connection()) {
        result.push_back(AssetConnectionInfo{
            .name = instance.name(),
            .connection_params = ConnectionParamsFromGrpcConnection(
                instance.details().service().grpc_connection()),
        });
      }
    }
    next_page_token = response.next_page_token();
  } while (!next_page_token.empty());

  if (total_instances == 0) {
    return NotFoundErrorBuilder() << "No asset instances providing ["
                                  << grpc_interface << "] installed.";
  }

  if (result.empty()) {
    return NotFoundErrorBuilder()
           << "Found " << total_instances << " asset instances providing ["
           << grpc_interface << "] but none had grpc connection info.";
  }

  return result;
}

}  // namespace simulation
}  // namespace intrinsic
