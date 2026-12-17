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

#include <unistd.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/synchronization/notification.h"
#include "grpcpp/security/server_credentials.h"
#include "grpcpp/server.h"
#include "grpcpp/server_builder.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/icon/standalone/scene_object_world_adapter.h"
#include "intrinsic/util/grpc/grpc.h"
#include "intrinsic/util/path_resolver/path_resolver.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/world.h"

ABSL_FLAG(std::string, world_gzf_file, "",
          "Path to the composed world .gzf file (required).");
ABSL_FLAG(std::string, world_id, std::string(intrinsic::icon::kDefaultWorldId),
          "World ID to serve (must match ICON's world_service_from_grpc "
          "world_id).");
ABSL_FLAG(std::string, listen_address, "127.0.0.1:10000",
          "gRPC listen address for ObjectWorldService.");

namespace {

// Resolves a CLI file path directly on disk first, falling back to Bazel
// runfiles lookup when the direct path does not exist.
std::string ResolveInputFilePath(const std::string& path) {
  if (path.empty() || access(path.c_str(), F_OK) == 0) {
    return path;
  }
  std::string resolved = intrinsic::PathResolver::ResolveRunfilesPath(path);
  if (!resolved.empty() && access(resolved.c_str(), F_OK) == 0) {
    return resolved;
  }
  return path;
}

// Loads the configured `.gzf` world, serves `SceneObjectWorldAdapter` over
// gRPC on `--listen_address`, and shuts down cleanly on `SIGTERM`.
absl::Status RunServer() {
  const std::string world_gzf_file =
      ResolveInputFilePath(absl::GetFlag(FLAGS_world_gzf_file));
  if (world_gzf_file.empty()) {
    return absl::InvalidArgumentError("--world_gzf_file must be specified.");
  }
  const std::string world_id = absl::GetFlag(FLAGS_world_id);
  const std::string listen_address = absl::GetFlag(FLAGS_listen_address);

  INTR_ASSIGN_OR_RETURN(intrinsic::World world,
                        intrinsic::icon::LoadWorldFromGzf(world_gzf_file));
  INTR_ASSIGN_OR_RETURN(
      const std::unique_ptr<intrinsic::icon::SceneObjectWorldAdapter>
          world_adapter,
      intrinsic::icon::SceneObjectWorldAdapter::Create(std::move(world),
                                                       world_id));

  LOG(INFO) << "Loaded world from " << world_gzf_file << " as '" << world_id
            << "'.";

  int bound_port = 0;
  grpc::ServerBuilder builder;
  builder.AddListeningPort(listen_address, grpc::InsecureServerCredentials(),
                           &bound_port);
  builder.RegisterService(world_adapter->service());
  const std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
  if (server == nullptr || bound_port == 0) {
    return absl::InternalError("Failed to start ObjectWorldService on " +
                               listen_address);
  }

  LOG(INFO) << "SceneObjectWorldAdapter listening on " << listen_address
            << " (port " << bound_port << ", world_id='" << world_id << "').";

  absl::Notification handlers_registered;
  return intrinsic::RegisterSignalHandlerAndWait(
      server.get(), intrinsic::ShutdownParams::Aggressive(),
      handlers_registered);
}

}  // namespace

int main(const int argc, char** argv) {
  InitIntrinsic(argv[0], argc, argv);
  if (const absl::Status status = RunServer(); !status.ok()) {
    LOG(ERROR) << "SceneObjectWorldAdapter failed: " << status.message();
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
