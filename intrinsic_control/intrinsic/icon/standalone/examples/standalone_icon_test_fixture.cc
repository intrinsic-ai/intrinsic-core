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

#include "intrinsic/icon/standalone/examples/standalone_icon_test_fixture.h"

#include <csignal>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/check.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/icon/actions/point_to_point_move_info.h"
#include "intrinsic/icon/cc_client/client.h"
#include "intrinsic/icon/cc_client/client_utils.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/common/id_types.h"
#include "intrinsic/icon/interprocess/shared_memory_manager/testing/unique_segment_name.h"
#include "intrinsic/icon/server/config/icon_main_config.pb.h"
#include "intrinsic/production/external/tsl/net.h"
#include "intrinsic/util/file_helpers.h"
#include "intrinsic/util/grpc/channel.h"
#include "intrinsic/util/grpc/connection_params.h"
#include "intrinsic/util/path_resolver/path_resolver.h"
#include "intrinsic/util/proto/get_text_proto.h"
#include "intrinsic/util/status/status_macros.h"
#include "ortools/base/file.h"

namespace intrinsic::icon {
namespace {

// Runfiles path to the standalone world adapter binary.
constexpr absl::string_view kWorldAdapterBinRunfilesPath =
    "intrinsic/icon/standalone/scene_object_world_adapter_main";
// Runfiles path to the standalone ICON server binary.
constexpr absl::string_view kIconServerBinRunfilesPath =
    "intrinsic/icon/server/generic_icon_machine_server";
// Timeout for establishing the initial gRPC channel to the ICON server.
constexpr absl::Duration kConnectTimeout = absl::Seconds(30);

// Loads an `IconMainConfig` textproto from `icon_config_runfiles_path`, sets
// its `ObjectWorldService` gRPC address to `world_service_address`, writes the
// patched textproto under `temp_dir_path`, and returns the output file path.
absl::StatusOr<std::string> CreateTempIconConfigWithWorldAddress(
    const absl::string_view icon_config_runfiles_path,
    const absl::string_view world_service_address,
    const absl::string_view temp_dir_path) {
  const std::string config_path =
      PathResolver::ResolveRunfilesPathForTest(icon_config_runfiles_path);
  intrinsic_proto::icon::IconMainConfig config;
  INTR_RETURN_IF_ERROR(GetTextProto(config_path, config));
  (*config.mutable_intrinsic_runtime()->mutable_interfaces())
      ["grpc://intrinsic_proto.world.ObjectWorldService"]
          .mutable_grpc()
          ->mutable_connection()
          ->set_address(std::string(world_service_address));

  std::string temp_config_path =
      absl::StrCat(temp_dir_path, "/temp_icon_main_config.pbtxt");
  INTR_RETURN_IF_ERROR(
      SetExpandedTextProto(temp_config_path, config, file::Defaults()));
  return temp_config_path;
}

}  // namespace

absl::StatusOr<std::unique_ptr<ScopedSubprocess>> ScopedSubprocess::Start(
    const absl::string_view program, const absl::Span<const std::string> args) {
  std::unique_ptr<ScopedSubprocess> scoped_subprocess =
      absl::WrapUnique(new ScopedSubprocess());
  scoped_subprocess->process_.SetParentDeathSignal(SIGTERM);
  scoped_subprocess->process_.SetProgram(program, args);
  INTR_RETURN_IF_ERROR(scoped_subprocess->process_.Start());
  if (!scoped_subprocess->process_.CheckRunning()) {
    const int exit_code = scoped_subprocess->process_.exit_code();
    if (exit_code != Subprocess::kNoExitCode) {
      return absl::InternalError(absl::StrCat("Subprocess ", program,
                                              " exited immediately with code ",
                                              exit_code, "."));
    }
    return absl::InternalError(
        absl::StrCat("Subprocess ", program, " exited immediately."));
  }
  return scoped_subprocess;
}

ScopedSubprocess::~ScopedSubprocess() {
  if (process_.Kill(SIGTERM).ok()) {
    process_.Wait().IgnoreError();
  }
}

StandaloneIconTestFixture::~StandaloneIconTestFixture() {
  // Tear down in reverse startup order so `generic_icon_machine_server`
  // disconnects before `subprocesses_` destroy shared memory and before
  // `world_adapter_` stops.
  icon_client_.reset();
  icon_channel_.reset();
  icon_server_.reset();
  while (!subprocesses_.empty()) {
    subprocesses_.pop_back();
  }
  world_adapter_.reset();
}

void StandaloneIconTestFixture::SetUp() {
  const StandaloneIconTestConfig config = TestConfig();
  world_port_ = tsl::net::PickUnusedPortOrDie();
  icon_port_ = tsl::net::PickUnusedPortOrDie();
  shm_namespace_ = UniqueMemoryNamespace();
  const std::string world_address = absl::StrCat("localhost:", world_port_);

  const absl::StatusOr<std::string> temp_icon_config_path =
      CreateTempIconConfigWithWorldAddress(config.icon_config_runfiles_path,
                                           world_address, temp_dir_.path());
  CHECK_OK(temp_icon_config_path);

  const std::vector<std::string> world_adapter_args = {
      absl::StrCat("--world_gzf_file=",
                   PathResolver::ResolveRunfilesPathForTest(
                       config.world_gzf_runfiles_path)),
      absl::StrCat("--world_id=", config.world_id),
      absl::StrCat("--listen_address=", world_address),
  };
  absl::StatusOr<std::unique_ptr<ScopedSubprocess>> world_adapter =
      ScopedSubprocess::Start(PathResolver::ResolveRunfilesPathForTest(
                                  kWorldAdapterBinRunfilesPath),
                              world_adapter_args);
  CHECK_OK(world_adapter);
  world_adapter_ = *std::move(world_adapter);

  CHECK_OK(StartHardwareModules(shm_namespace_, temp_dir_.path()));

  const std::vector<std::string> icon_server_args = {
      absl::StrCat("--config_pbtxt_file=", *temp_icon_config_path),
      absl::StrCat("--icon_server_port=", icon_port_),
      absl::StrCat("--resource_id=", config.resource_id),
      "--non_realtime",
      // Avoid a 5s cluster DNS fallback wait when `DataLogger` is absent.
      "--nouse_runtime_asset_fallback",
      absl::StrCat("--shared_memory_namespace_testonly=", shm_namespace_),
  };
  absl::StatusOr<std::unique_ptr<ScopedSubprocess>> icon_server =
      ScopedSubprocess::Start(
          PathResolver::ResolveRunfilesPathForTest(kIconServerBinRunfilesPath),
          icon_server_args);
  CHECK_OK(icon_server);
  icon_server_ = *std::move(icon_server);

  absl::StatusOr<std::shared_ptr<Channel>> icon_channel =
      Channel::MakeFromAddress(ConnectionParams::LocalPort(icon_port_),
                               kConnectTimeout);
  CHECK_OK(icon_channel);
  icon_channel_ = *std::move(icon_channel);
  icon_client_ = std::make_unique<Client>(icon_channel_);
  CHECK_OK(icon_client_->Enable());
}

void StandaloneIconTestFixture::TearDown() {
  if (icon_client_ != nullptr) {
    CHECK_OK(icon_client_->Disable());
  }
}

absl::Status StandaloneIconTestFixture::StartSubprocess(
    const absl::string_view program, const absl::Span<const std::string> args) {
  INTR_ASSIGN_OR_RETURN(std::unique_ptr<ScopedSubprocess> subprocess,
                        ScopedSubprocess::Start(program, args));
  subprocesses_.push_back(std::move(subprocess));
  return absl::OkStatus();
}

absl::Status StandaloneIconTestFixture::MovePartAndWait(
    const absl::string_view part_name,
    const absl::Span<const double> goal_position,
    const absl::Duration timeout) const {
  INTR_ASSIGN_OR_RETURN(
      const std::unique_ptr<Session> session,
      Session::Start(icon_channel_, {std::string(part_name)}));
  const std::vector<double> zero_velocity(goal_position.size(), 0.0);
  // Action and reaction identifiers scoped to this single-move session.
  constexpr ActionInstanceId kMoveActionId(1);
  constexpr ReactionHandle kDoneHandle(1);
  const ActionDescriptor move =
      ActionDescriptor(PointToPointMoveInfo::kActionTypeName, kMoveActionId,
                       std::string(part_name))
          .WithFixedParams(
              CreatePointToPointMoveFixedParams(goal_position, zero_velocity))
          .WithReaction(ReactionDescriptor(IsDone()).WithHandle(kDoneHandle));
  INTR_ASSIGN_OR_RETURN(const Action move_action, session->AddAction(move));
  INTR_RETURN_IF_ERROR(session->StartAction(move_action));
  return session->RunWatcherLoopUntilReaction(kDoneHandle,
                                              absl::Now() + timeout);
}

absl::StatusOr<Client> StandaloneIconTestFixture::GetIconClient() const {
  if (icon_channel_ == nullptr) {
    return absl::FailedPreconditionError(
        "ICON channel is not connected; ensure SetUp succeeded.");
  }
  return Client(icon_channel_);
}

}  // namespace intrinsic::icon
