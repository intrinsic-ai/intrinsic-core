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

#ifndef INTRINSIC_SIMULATION_SERVICE_ASSET_INSTANCES_UTILS_H_
#define INTRINSIC_SIMULATION_SERVICE_ASSET_INSTANCES_UTILS_H_

#include <string>
#include <string_view>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic/assets/proto/v1/asset_instances.grpc.pb.h"
#include "intrinsic/util/grpc/connection_params.h"

namespace intrinsic {
namespace simulation {

struct AssetConnectionInfo {
  std::string name;
  ConnectionParams connection_params;
};

// Queries the asset instances service for all installed assets providing the
// given gRPC interface URI (e.g., "grpc://intrinsic_proto.icon.v1.IconApi").
// Returns a `NotFoundError` if no matching assets are found.
absl::StatusOr<std::vector<AssetConnectionInfo>> GetAssetInstanceConnections(
    std::string_view asset_instances_address,
    absl::Duration grpc_connect_timeout, std::string_view grpc_interface);

// Variant that takes a connected AssetInstancesReader stub.
absl::StatusOr<std::vector<AssetConnectionInfo>> GetAssetInstanceConnections(
    intrinsic_proto::assets::v1::AssetInstancesReader::
        StubInterface* absl_nonnull stub,
    std::string_view grpc_interface);

}  // namespace simulation
}  // namespace intrinsic

#endif  // INTRINSIC_SIMULATION_SERVICE_ASSET_INSTANCES_UTILS_H_
