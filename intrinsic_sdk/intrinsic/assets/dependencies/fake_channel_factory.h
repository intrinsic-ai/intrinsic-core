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

#ifndef INTRINSIC_ASSETS_DEPENDENCIES_FAKE_CHANNEL_FACTORY_H_
#define INTRINSIC_ASSETS_DEPENDENCIES_FAKE_CHANNEL_FACTORY_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"

namespace intrinsic::assets::dependencies {

// Creates a minimal `ResolvedDependency` with a gRPC connection entry for each
// interface in `ifaces`, suitable for passing to `FakeChannelFactory` when
// `validate_resolved_dependency` is true.
intrinsic_proto::assets::v1::ResolvedDependency MakeFakeGrpcResolvedDependency(
    absl::Span<const absl::string_view> ifaces);

// Test double for `ChannelFactory` that returns preconfigured channels or
// errors without making network connections.
class FakeChannelFactory : public ChannelFactory {
 public:
  struct Options {
    // When true (default), validates that `dep` contains a valid gRPC
    // connection for each requested interface (matching `DefaultChannelFactory`
    // validation) before returning the configured fake channel or error,
    // without making any network connections. Set to false to ignore `dep`.
    bool validate_resolved_dependency = true;
  };

  // Returns `channel_or_error` for every requested interface. By default
  // validates `dep` before returning `channel_or_error`; set
  // `options.validate_resolved_dependency = false` to ignore `dep`.
  explicit FakeChannelFactory(
      absl::StatusOr<std::shared_ptr<grpc::Channel>> channel_or_error);
  FakeChannelFactory(
      absl::StatusOr<std::shared_ptr<grpc::Channel>> channel_or_error,
      Options options);

  // Maps interface URIs to channels (or errors). Returns `NotFoundError` for
  // interfaces that are not in the map. By default validates `dep` before
  // returning the mapped channel or error; set
  // `options.validate_resolved_dependency = false` to ignore `dep`.
  explicit FakeChannelFactory(
      absl::flat_hash_map<std::string,
                          absl::StatusOr<std::shared_ptr<grpc::Channel>>>
          channels_by_interface);
  FakeChannelFactory(
      absl::flat_hash_map<std::string,
                          absl::StatusOr<std::shared_ptr<grpc::Channel>>>
          channels_by_interface,
      Options options);

 protected:
  absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>> ConnectManyImpl(
      const intrinsic_proto::assets::v1::ResolvedDependency& dep,
      absl::Span<const absl::string_view> ifaces) const override;

 private:
  std::optional<absl::StatusOr<std::shared_ptr<grpc::Channel>>>
      default_channel_or_error_;
  absl::flat_hash_map<std::string,
                      absl::StatusOr<std::shared_ptr<grpc::Channel>>>
      channels_by_interface_;
  Options options_;
};

}  // namespace intrinsic::assets::dependencies

#endif  // INTRINSIC_ASSETS_DEPENDENCIES_FAKE_CHANNEL_FACTORY_H_
