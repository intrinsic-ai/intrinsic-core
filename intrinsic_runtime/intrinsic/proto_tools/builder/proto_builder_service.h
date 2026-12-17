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

#ifndef INTRINSIC_EXECUTIVE_TOOLS_PROTO_BUILDER_SERVICE_H_
#define INTRINSIC_EXECUTIVE_TOOLS_PROTO_BUILDER_SERVICE_H_

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/btree_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "intrinsic_runtime/intrinsic/proto_tools/util/descriptor_pool_loader.h"
#include "intrinsic/assets/proto/installed_assets.grpc.pb.h"
#include "intrinsic/executive/proto/proto_builder.grpc.pb.h"
#include "intrinsic/executive/proto/proto_builder.pb.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/time/clock.h"

namespace intrinsic::executive {

class ProtoBuilderService
    : public intrinsic_proto::executive::ProtoBuilder::Service {
 public:
  ProtoBuilderService(
      std::shared_ptr<
          intrinsic_proto::assets::v1::InstalledAssets::StubInterface>
          installed_assets_stub,
      absl::Duration poll_interval, const ClockInterface& clock,
      absl::AnyInvocable<void()> on_poll_done = nullptr);
  ~ProtoBuilderService() override;

  ProtoBuilderService(const ProtoBuilderService&) = delete;
  ProtoBuilderService& operator=(const ProtoBuilderService&) = delete;

  grpc::Status Compile(
      grpc::ServerContext* context,
      const intrinsic_proto::executive::ProtoCompileRequest* request,
      intrinsic_proto::executive::ProtoCompileResponse* response) override;

  grpc::Status Compose(
      grpc::ServerContext* context,
      const intrinsic_proto::executive::ProtoComposeRequest* request,
      intrinsic_proto::executive::ProtoComposeResponse* response) override;

  grpc::Status GetWellKnownTypes(
      grpc::ServerContext* context,
      const intrinsic_proto::executive::GetWellKnownTypesRequest* request,
      intrinsic_proto::executive::GetWellKnownTypesResponse* response) override;

  grpc::Status GetBuilderType(
      grpc::ServerContext* context,
      const intrinsic_proto::executive::GetBuilderTypeRequest* request,
      intrinsic_proto::executive::BuilderType* response) override;

  grpc::Status ListBuilderTypes(
      grpc::ServerContext* context,
      const intrinsic_proto::executive::ListBuilderTypesRequest* request,
      intrinsic_proto::executive::ListBuilderTypesResponse* response) override;

 private:
  void PollingThreadMain(StopToken stop_token);
  absl::Status UpdateMergedPoolWithInstalledSkills(
      const StopToken& stop_token,
      absl::btree_map<std::string, std::string>& cached_skill_id_versions)
      ABSL_LOCKS_EXCLUDED(mutex_);
  absl::Status UpdateMergedPool(
      absl::Span<const intrinsic_proto::assets::v1::InstalledAsset>
          skill_assets) ABSL_LOCKS_EXCLUDED(mutex_);

  // Registers multiple versions of the same well-known type. The first given
  // version is considered the default version.
  void RegisterWellKnownType(
      std::vector<std::pair<std::string_view, std::string_view>>
          full_names_and_display_versions);

  // Registers a a well-known type which only has a single version.
  void RegisterWellKnownType(std::string_view full_name,
                             std::string_view display_version = "") {
    return RegisterWellKnownType({{full_name, display_version}});
  }

  // Checks if there are any files in the well-known types file descriptor set
  // which are not required/used.
  void CheckWellKnownTypesContainOnlyRequiredFiles(
      const std::vector<std::string>& additional_required_files) const;

  // Ensures that descriptor only contains types from well_known_types_ at its
  // top level fields.
  absl::Status CheckContainsOnlyWellKnownTypes(
      const google::protobuf::DescriptorProto& descriptor);

  std::vector<const google::protobuf::Descriptor*> well_known_types_;
  absl::flat_hash_set<std::string> well_known_types_names_;
  std::vector<intrinsic_proto::executive::TypeWithVersions>
      well_known_types_with_versions_;
  std::unique_ptr<LoadedDescriptorPool> well_known_types_loaded_pool_;

  absl::Mutex mutex_;
  // Merged from the well-known types and the descriptors of all installed
  // skills, or only from the well-known types if there is no installed assets
  // service or if merging failed.
  std::unique_ptr<LoadedDescriptorPool> merged_pool_ ABSL_GUARDED_BY(mutex_);
  // Same as 'merged_pool_' but with descriptors adapted for DebugString().
  std::unique_ptr<LoadedDescriptorPool> merged_pool_for_printing_
      ABSL_GUARDED_BY(mutex_);
  std::vector<intrinsic_proto::executive::BuilderType> merged_pool_types_
      ABSL_GUARDED_BY(mutex_);

  std::shared_ptr<intrinsic_proto::assets::v1::InstalledAssets::StubInterface>
      installed_assets_stub_;

  intrinsic::Thread polling_thread_;
  absl::Duration poll_interval_;
  absl::AnyInvocable<void()> on_poll_done_;
  const ClockInterface& clock_;
};

}  // namespace intrinsic::executive

#endif  // INTRINSIC_EXECUTIVE_TOOLS_PROTO_BUILDER_SERVICE_H_
