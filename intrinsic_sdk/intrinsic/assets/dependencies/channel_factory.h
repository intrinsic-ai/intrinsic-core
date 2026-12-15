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

#ifndef INTRINSIC_ASSETS_DEPENDENCIES_CHANNEL_FACTORY_H_
#define INTRINSIC_ASSETS_DEPENDENCIES_CHANNEL_FACTORY_H_

#include <array>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "grpcpp/channel.h"
#include "grpcpp/support/channel_arguments.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::assets::dependencies {

// Creates gRPC channels for communicating with providers in a
// `ResolvedDependency`.
//
// Mirrors `Connect()` and `ConnectMany()` in
// `intrinsic/assets/dependencies/utils.h`, adding a level of indirection so
// skills and services can inject a fake factory (e.g. `FakeChannelFactory`) in
// tests instead of dialing over the network. Subclasses implement
// `ConnectManyImpl()`, which powers both `Connect()` and `ConnectMany()`.
//
// Implementations must be thread-safe so a single factory instance can be
// shared across concurrent callers.
class ChannelFactory {
 public:
  virtual ~ChannelFactory() = default;

  // Creates a gRPC channel for communicating with the provider of `iface` in
  // `dep`. Delegates to `ConnectMany(dep, {iface})`.
  absl::StatusOr<std::shared_ptr<grpc::Channel>> Connect(
      const intrinsic_proto::assets::v1::ResolvedDependency& dep,
      absl::string_view iface) const;

  // Creates gRPC channels for communicating with the providers of `ifaces` in
  // `dep`, in the same order as `ifaces`.
  template <size_t N>
  absl::StatusOr<std::array<std::shared_ptr<grpc::Channel>, N>> ConnectMany(
      const intrinsic_proto::assets::v1::ResolvedDependency& dep,
      const absl::string_view (&ifaces)[N]) const {
    INTR_ASSIGN_OR_RETURN(std::vector<std::shared_ptr<grpc::Channel>> vec,
                          ConnectManyImpl(dep, ifaces));
    if (vec.size() != N) {
      return absl::InternalError(absl::StrCat(
          "ConnectManyImpl() returned ", vec.size(), " channels, want ", N));
    }
    std::array<std::shared_ptr<grpc::Channel>, N> channels;
    for (size_t i = 0; i < N; ++i) {
      channels[i] = std::move(vec[i]);
    }
    return channels;
  }

 protected:
  // Connects to each interface in `ifaces`, returning exactly one channel per
  // interface in the same order as `ifaces`. `ConnectMany()` returns an
  // internal error if the number of channels does not match.
  //
  // This is the only method subclasses are required to implement. Subclasses
  // may share channels across interfaces that have identical connection
  // details or validate all interfaces before connecting.
  virtual absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>>
  ConnectManyImpl(const intrinsic_proto::assets::v1::ResolvedDependency& dep,
                  absl::Span<const absl::string_view> ifaces) const = 0;
};

// Default `ChannelFactory` that connects the same way as
// `assets::dependencies::Connect()` and `assets::dependencies::ConnectMany()`,
// using the `grpc::ChannelArguments` passed at construction time.
class DefaultChannelFactory : public ChannelFactory {
 public:
  explicit DefaultChannelFactory(
      ::grpc::ChannelArguments channel_args = ::grpc::ChannelArguments());

 protected:
  absl::StatusOr<std::vector<std::shared_ptr<grpc::Channel>>> ConnectManyImpl(
      const intrinsic_proto::assets::v1::ResolvedDependency& dep,
      absl::Span<const absl::string_view> ifaces) const override;

 private:
  ::grpc::ChannelArguments channel_args_;
};

}  // namespace intrinsic::assets::dependencies

#endif  // INTRINSIC_ASSETS_DEPENDENCIES_CHANNEL_FACTORY_H_
