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

#include "intrinsic/icon/standalone/scene_object_world_adapter.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "grpcpp/server.h"
#include "grpcpp/server_builder.h"
#include "grpcpp/support/channel_arguments.h"
#include "internal/testing.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/util/path_resolver/path_resolver.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/objects/object_world_ids.h"
#include "intrinsic/world/objects/world_object.h"
#include "intrinsic/world/proto/object_world_service.grpc.pb.h"
#include "intrinsic/world/proto/object_world_service.pb.h"
#include "intrinsic/world/world.h"

namespace intrinsic::icon {
namespace {

using ::absl_testing::StatusIs;
using ::testing::SizeIs;

// Runfiles path to the composed KUKA KR6 R900-2 test world built by
// `scene_object_world`.
constexpr absl::string_view kTestWorldRunfilesPath =
    "intrinsic/icon/standalone/kuka_kr6_test_world.gzf";

// Holds a running in-process gRPC server and `ObjectWorldClient` backed by
// `SceneObjectWorldAdapter` for unit testing.
class InProcessWorldClient {
 public:
  // Starts an in-process gRPC server serving `world` under `world_id` (defaults
  // to `kDefaultWorldId`) and returns a connected `ObjectWorldClient`.
  static absl::StatusOr<InProcessWorldClient> Start(
      World world, const absl::string_view world_id = kDefaultWorldId) {
    INTR_ASSIGN_OR_RETURN(
        std::unique_ptr<SceneObjectWorldAdapter> adapter,
        SceneObjectWorldAdapter::Create(std::move(world), world_id));
    if (adapter == nullptr || adapter->service() == nullptr) {
      return absl::InternalError(
          "SceneObjectWorldAdapter::Create returned a null adapter or "
          "service.");
    }
    std::unique_ptr<grpc::Server> server =
        grpc::ServerBuilder()
            .RegisterService(adapter->service())
            .BuildAndStart();
    if (server == nullptr) {
      return absl::InternalError("Failed to start in-process gRPC server.");
    }
    std::shared_ptr<intrinsic_proto::world::ObjectWorldService::StubInterface>
        stub = intrinsic_proto::world::ObjectWorldService::NewStub(
            server->InProcessChannel(grpc::ChannelArguments()));
    if (stub == nullptr) {
      server->Shutdown();
      return absl::InternalError("Failed to create ObjectWorldService stub.");
    }
    return InProcessWorldClient(
        std::move(adapter), std::move(server),
        world::ObjectWorldClient(world_id, std::move(stub)));
  }

  InProcessWorldClient(InProcessWorldClient&&) noexcept = default;
  InProcessWorldClient& operator=(InProcessWorldClient&&) = delete;

  ~InProcessWorldClient() {
    if (server_ != nullptr) {
      server_->Shutdown();
    }
  }

  const world::ObjectWorldClient& client() const { return client_; }
  grpc::Server& server() const { return *server_; }

 private:
  InProcessWorldClient(std::unique_ptr<SceneObjectWorldAdapter> adapter,
                       std::unique_ptr<grpc::Server> server,
                       world::ObjectWorldClient client)
      : adapter_(std::move(adapter)),
        server_(std::move(server)),
        client_(std::move(client)) {}

  // `adapter_` must be declared before `server_` so `server_` is shut down and
  // destroyed before `adapter_` is destroyed.
  std::unique_ptr<SceneObjectWorldAdapter> adapter_;
  std::unique_ptr<grpc::Server> server_;
  world::ObjectWorldClient client_;
};

TEST(LoadWorldFromGzfTest, RejectsEmptyPath) {
  EXPECT_THAT(LoadWorldFromGzf(""),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(LoadWorldFromGzfTest, RejectsMissingFile) {
  const std::string missing_path = ::testing::TempDir() + "/missing_world.gzf";
  EXPECT_THAT(LoadWorldFromGzf(missing_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(SceneObjectWorldAdapterTest, RejectsEmptyWorldId) {
  EXPECT_THAT(SceneObjectWorldAdapter::Create(World::CreateEmptyWorld(), ""),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(SceneObjectWorldAdapterTest, ServesCustomWorldId) {
  ASSERT_OK_AND_ASSIGN(
      const InProcessWorldClient world_client,
      InProcessWorldClient::Start(World::CreateEmptyWorld(), "custom_world"));
  ASSERT_OK_AND_ASSIGN(const world::WorldObject root,
                       world_client.client().GetRootObject());
  EXPECT_EQ(root.Id(), RootObjectId());

  const world::ObjectWorldClient default_world_client(
      kDefaultWorldId,
      intrinsic_proto::world::ObjectWorldService::NewStub(
          world_client.server().InProcessChannel(grpc::ChannelArguments())));
  // The service only registered `"custom_world"` and never registered
  // `kDefaultWorldId`, so querying `kDefaultWorldId` must return `NOT_FOUND`.
  EXPECT_THAT(default_world_client.GetRootObject(),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST(SceneObjectWorldAdapterTest, ServesComposedKukaWorld) {
  ASSERT_OK_AND_ASSIGN(
      World world, LoadWorldFromGzf(PathResolver::ResolveRunfilesPathForTest(
                       kTestWorldRunfilesPath)));
  ASSERT_OK_AND_ASSIGN(const InProcessWorldClient world_client,
                       InProcessWorldClient::Start(std::move(world)));

  ASSERT_OK_AND_ASSIGN(const world::WorldObject root,
                       world_client.client().GetRootObject());
  // Every `ObjectWorld` has a built-in synthetic root object whose ID and name
  // are always `RootObjectId()` and `RootObjectName()`. The robot named
  // `"robot"` is attached as a child of that root (verified below).
  EXPECT_EQ(root.Id(), RootObjectId());
  EXPECT_EQ(root.Name(), RootObjectName());

  ASSERT_OK_AND_ASSIGN(const std::vector<world::WorldObject> objects,
                       world_client.client().ListObjects());
  EXPECT_THAT(objects, SizeIs(2));

  ASSERT_OK_AND_ASSIGN(
      const world::KinematicObject robot,
      world_client.client().GetKinematicObject(WorldObjectName("robot")));
  EXPECT_EQ(robot.Name(), WorldObjectName("robot"));
  EXPECT_EQ(robot.Proto().type(),
            intrinsic_proto::world::ObjectType::KINEMATIC_OBJECT);
  const eigenmath::VectorXd positions = robot.JointPositions();
  EXPECT_EQ(positions.size(), 6);

  EXPECT_THAT(world_client.client().GetObject(WorldObjectName("missing_robot")),
              StatusIs(absl::StatusCode::kNotFound));

  const world::ObjectWorldClient wrong_world_client(
      "other_world",
      intrinsic_proto::world::ObjectWorldService::NewStub(
          world_client.server().InProcessChannel(grpc::ChannelArguments())));
  EXPECT_THAT(wrong_world_client.GetRootObject(),
              StatusIs(absl::StatusCode::kNotFound));
}

}  // namespace
}  // namespace intrinsic::icon
