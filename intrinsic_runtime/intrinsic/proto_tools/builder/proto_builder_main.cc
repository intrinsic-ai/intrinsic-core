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

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

#include "absl/flags/flag.h"
#include "absl/log/check.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/time/time.h"
#include "grpc/grpc.h"
#include "grpcpp/channel.h"
#include "grpcpp/security/credentials.h"
#include "grpcpp/security/server_credentials.h"
#include "grpcpp/server.h"
#include "grpcpp/server_builder.h"
#include "intrinsic_runtime/intrinsic/proto_tools/builder/extended_status_codes.h"
#include "intrinsic_runtime/intrinsic/proto_tools/builder/proto_builder_service.h"
#include "intrinsic/assets/proto/installed_assets.grpc.pb.h"
#include "intrinsic/connect/cc/grpc/channel.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/util/path_resolver/path_resolver.h"
#include "intrinsic/util/status/status_specs.h"
#include "intrinsic/util/time/clock.h"

ABSL_FLAG(int32_t, port, 8080, "Port to listen on for gRPC service.");

ABSL_FLAG(std::string, installed_assets_service_address, "",
          "Address of the installed assets service in the form 'host:port'.");
ABSL_FLAG(absl::Duration, poll_interval, absl::Seconds(10),
          "Interval for polling the installed assets service for changes to "
          "the installed assets.");

int main(int argc, char* argv[]) {
  InitIntrinsic(argv[0], argc, argv);

  QCHECK_OK(intrinsic::InitExtendedStatusSpecs(
      intrinsic::executive::kProtoBuilderExtendedStatusComponent,
      intrinsic::PathResolver::ResolveRunfilesPath(
          intrinsic::executive::kProtoBuilderExtendedStatusFile)));

  const std::string server_address =
      absl::StrFormat("[::]:%d", absl::GetFlag(FLAGS_port));

  grpc::ServerBuilder builder;
  builder.AddListeningPort(server_address,
                           grpc::InsecureServerCredentials());  // NOLINT
  // "0" means no port reuse. Allowing other servers on the same port could
  // introduce hard-to-debug behavior or flaky tests.
  builder.AddChannelArgument(GRPC_ARG_ALLOW_REUSEPORT, 0);

  std::shared_ptr<intrinsic_proto::assets::v1::InstalledAssets::StubInterface>
      installed_assets_stub;
  if (const std::string address =
          absl::GetFlag(FLAGS_installed_assets_service_address);
      !address.empty()) {
    absl::StatusOr<std::shared_ptr<grpc::Channel>> channel =
        intrinsic::connect::GrpcChannel(address)
            .WithChannelCredentials(
                grpc::InsecureChannelCredentials())  // NOLINT
            .WithUnlimitedMessageSizeChannelArgs()
            .WithCheckChannelHealth()
            .Connect();
    QCHECK_OK(channel) << "Channel to installed assets is not healthy";
    installed_assets_stub =
        intrinsic_proto::assets::v1::InstalledAssets::NewStub(*channel);
  }

  intrinsic::executive::ProtoBuilderService service(
      std::move(installed_assets_stub), absl::GetFlag(FLAGS_poll_interval),
      *intrinsic::RealClock::GetInstance());
  builder.RegisterService(&service);

  std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
  server->Wait();

  return EXIT_SUCCESS;
}
