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

#include "intrinsic_runtime/intrinsic/proto_tools/builder/proto_builder_service.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/btree_map.h"
#include "absl/container/btree_set.h"
#include "absl/container/flat_hash_set.h"
#include "absl/functional/any_invocable.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/descriptor_database.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "google/protobuf/util/message_differencer.h"
#include "grpcpp/client_context.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "intrinsic_runtime/intrinsic/proto_tools/builder/descriptor_merge.h"
#include "intrinsic_runtime/intrinsic/proto_tools/util/descriptor_pool_loader.h"
#include "intrinsic_runtime/intrinsic/proto_tools/util/json_name.h"
#include "intrinsic/assets/id_utils.h"
#include "intrinsic/assets/proto/asset_type.pb.h"
#include "intrinsic/assets/proto/installed_assets.grpc.pb.h"
#include "intrinsic/assets/proto/installed_assets.pb.h"
#include "intrinsic/assets/proto/view.pb.h"
#include "intrinsic/executive/proto/proto_builder.pb.h"
#include "intrinsic/skills/proto/processed_skill_manifest.pb.h"
#include "intrinsic/skills/proto/skill_manifest.pb.h"
#include "intrinsic/util/grpc/grpc.h"
#include "intrinsic/util/log_lines.h"
#include "intrinsic/util/pagination/page_size.h"
#include "intrinsic/util/pagination/page_token.pb.h"
#include "intrinsic/util/pagination/page_token_manager.h"
#include "intrinsic/util/proto/compile_utils.h"
#include "intrinsic/util/proto/descriptor_pools.h"
#include "intrinsic/util/proto/descriptor_proto_visitor.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_macros_grpc.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "intrinsic/util/time/clock.h"

namespace intrinsic::executive {

namespace {

constexpr std::string_view kUnversioned = "unversioned";
constexpr std::string_view kWellKnownTypesSourceName = "well-known types";

absl::Status ResolveImports(
    const google::protobuf::DescriptorProto& descriptor,
    const google::protobuf::DescriptorPool& descriptor_pool,
    absl::flat_hash_set<std::string>& imports) {
  for (const google::protobuf::FieldDescriptorProto& field :
       descriptor.field()) {
    if (field.type() == google::protobuf::FieldDescriptorProto::TYPE_MESSAGE) {
      absl::string_view full_name = field.type_name();
      if (absl::StartsWith(full_name, ".")) {
        full_name = full_name.substr(1);
      }
      const google::protobuf::Descriptor* type_descriptor =
          descriptor_pool.FindMessageTypeByName(full_name);
      if (type_descriptor == nullptr) {
        return absl::InvalidArgumentError(
            absl::StrFormat("Cannot find field type %s", field.type_name()));
      }
      if (imports.contains(type_descriptor->file()->name())) continue;
      imports.emplace(type_descriptor->file()->name());
      google::protobuf::DescriptorProto type_descriptor_proto;
      type_descriptor->CopyTo(&type_descriptor_proto);
      INTR_RETURN_IF_ERROR(
          ResolveImports(type_descriptor_proto, descriptor_pool, imports));
    }
  }
  for (const google::protobuf::DescriptorProto& nested_type :
       descriptor.nested_type()) {
    INTR_RETURN_IF_ERROR(ResolveImports(nested_type, descriptor_pool, imports));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::vector<intrinsic_proto::assets::v1::InstalledAsset>>
CallListInstalledSkillAssets(
    intrinsic_proto::assets::v1::InstalledAssets::StubInterface& stub,
    intrinsic_proto::catalog::AssetViewType view, const StopToken& stop_token) {
  // Use max page size for cheap views and a smaller page size for views that
  // include file descriptor sets.
  const int64_t page_size =
      view <= intrinsic_proto::catalog::ASSET_VIEW_TYPE_VERSIONS ? 200 : 50;
  intrinsic_proto::assets::v1::ListInstalledAssetsRequest request;
  request.set_page_size(page_size);
  request.mutable_strict_filter()->add_asset_types(
      intrinsic_proto::assets::ASSET_TYPE_SKILL);
  request.set_view(view);

  std::vector<intrinsic_proto::assets::v1::InstalledAsset> assets;
  do {
    if (stop_token.stop_requested()) {
      return absl::CancelledError("Polling stopped");
    }
    grpc::ClientContext context;
    ConfigureClientContext(&context);

    intrinsic_proto::assets::v1::ListInstalledAssetsResponse response;
    INTR_RETURN_IF_ERROR(
        ToAbslStatus(stub.ListInstalledAssets(&context, request, &response)));
    assets.insert(
        assets.end(),
        std::make_move_iterator(response.mutable_installed_assets()->begin()),
        std::make_move_iterator(response.mutable_installed_assets()->end()));
    request.set_page_token(response.next_page_token());
  } while (!request.page_token().empty());

  return assets;
}

using IdVersionsById = absl::btree_map<std::string, std::string>;

absl::StatusOr<IdVersionsById> CollectIdVersionsById(
    absl::Span<const intrinsic_proto::assets::v1::InstalledAsset>
        installed_assets) {
  IdVersionsById id_versions_by_id;
  for (const intrinsic_proto::assets::v1::InstalledAsset& asset :
       installed_assets) {
    INTR_ASSIGN_OR_RETURN(
        std::string id,
        assets::IdFromProto(asset.metadata().id_version().id()));
    INTR_ASSIGN_OR_RETURN(
        std::string id_version,
        assets::IdVersionFromProto(asset.metadata().id_version()));
    id_versions_by_id.try_emplace(std::move(id), std::move(id_version));
  }
  return id_versions_by_id;
}

// Returns one line per asset with an optional tag if it is new, removed or
// updated, e.g., "[new] ai.intrinsic.my_skill.1.0.0".
std::vector<std::string> DescribeDiff(const IdVersionsById& old_id_versions,
                                      const IdVersionsById& new_id_versions) {
  std::vector<std::string> lines;
  for (const auto& [id, new_id_version] : new_id_versions) {
    auto it = old_id_versions.find(id);
    if (it == old_id_versions.end()) {
      lines.push_back(absl::StrCat("[new] ", new_id_version));
    } else {
      const std::string& old_id_version = it->second;
      if (old_id_version != new_id_version) {
        lines.push_back(
            absl::StrCat("[updated] ", old_id_version, " -> ", new_id_version));
      } else {
        lines.push_back(new_id_version);  // unchanged
      }
    }
  }
  for (const auto& [id, old_id_version] : old_id_versions) {
    if (!new_id_versions.contains(id)) {
      lines.push_back(absl::StrCat("[removed] ", old_id_version));
    }
  }
  return lines;
}

void SleepUntilWithStopToken(absl::Time deadline, const StopToken& stop_token,
                             const ClockInterface& clock) {
  while (!stop_token.stop_requested()) {
    const absl::Duration remaining = deadline - clock.Now();
    if (remaining <= absl::ZeroDuration()) {
      return;
    }
    absl::SleepFor(std::min(remaining, absl::Milliseconds(100)));
  }
}

using SkillAssetsById =
    absl::btree_map<std::string,
                    const intrinsic_proto::assets::v1::InstalledAsset*>;

absl::StatusOr<SkillAssetsById> SkillAssetsToMap(
    absl::Span<const intrinsic_proto::assets::v1::InstalledAsset>
        skill_assets) {
  SkillAssetsById skill_assets_by_id;
  for (const intrinsic_proto::assets::v1::InstalledAsset& asset :
       skill_assets) {
    INTR_ASSIGN_OR_RETURN(
        std::string id,
        assets::IdFromProto(asset.metadata().id_version().id()));
    skill_assets_by_id.try_emplace(std::move(id), &asset);
  }
  return skill_assets_by_id;
}

absl::StatusOr<PartiallyMergeFileDescriptorSetsResult>
CallPartiallyMergeFileDescriptorSets(
    const google::protobuf::FileDescriptorSet& well_known_types,
    const SkillAssetsById& skill_assets_by_id) {
  // PartiallyMergeFileDescriptorSets() expects inputs in priority order:
  // Well-known types first, then skill sets sorted by ID.
  std::vector<NamedFileDescriptorSet> sets = {
      {.file_descriptor_set = &well_known_types,
       .name = kWellKnownTypesSourceName}};
  sets.reserve(skill_assets_by_id.size() + 1);
  for (const auto& [id, asset] : skill_assets_by_id) {
    sets.push_back(
        {.file_descriptor_set = &asset->metadata().file_descriptor_set(),
         .name = id});
  }

  return PartiallyMergeFileDescriptorSets(sets);
}

std::vector<intrinsic_proto::executive::BuilderType> CreateBuilderTypes(
    const PartiallyMergeFileDescriptorSetsResult& merge_result,
    const absl::flat_hash_set<std::string>& registered_well_known_types,
    const SkillAssetsById& skill_assets_by_id) {
  absl::flat_hash_set<std::string_view> skill_parameter_types;
  absl::flat_hash_set<std::string_view> skill_return_value_types;
  for (const auto& [id, asset] : skill_assets_by_id) {
    const intrinsic_proto::skills::SkillDetails& details =
        asset->skill_specific_metadata().details();
    if (!details.parameter().message_full_name().empty()) {
      skill_parameter_types.insert(details.parameter().message_full_name());
    }
    if (!details.execute_result().message_full_name().empty()) {
      skill_return_value_types.insert(
          details.execute_result().message_full_name());
    }
  }

  auto create_type = [&](const std::string& full_name,
                         absl::Span<const std::string> source_names) {
    intrinsic_proto::executive::BuilderType type;
    type.set_full_name(full_name);
    for (const std::string& source_name : source_names) {
      // The source names used it the call to PartiallyMergeFileDescriptorSets()
      // were either 'kWellKnownTypesSourceName' or asset IDs.
      if (source_name != kWellKnownTypesSourceName) {
        *type.add_sources()->mutable_asset_id() =
            skill_assets_by_id.at(source_name)->metadata().id_version().id();
      }
    }
    if (registered_well_known_types.contains(full_name)) {
      type.add_tags(
          absl::StartsWith(full_name, "google.protobuf.")
              ? intrinsic_proto::executive::BuilderType::PROTOBUF_WELL_KNOWN
              : intrinsic_proto::executive::BuilderType::INTRINSIC_WELL_KNOWN);
    }
    if (skill_parameter_types.contains(full_name)) {
      type.add_tags(intrinsic_proto::executive::BuilderType::SKILL_PARAM);
    }
    if (skill_return_value_types.contains(full_name)) {
      type.add_tags(intrinsic_proto::executive::BuilderType::SKILL_RETURN);
    }
    return type;
  };

  std::vector<intrinsic_proto::executive::BuilderType> types;
  types.reserve(merge_result.merged_types.size() +
                merge_result.omitted_types.size());
  for (const auto& [full_name, info] : merge_result.merged_types) {
    intrinsic_proto::executive::BuilderType& type =
        types.emplace_back(create_type(full_name, info.source_names));
    type.mutable_supported()->set_file(info.file_name);
  }
  for (const auto& [full_name, info] : merge_result.omitted_types) {
    intrinsic_proto::executive::BuilderType& type =
        types.emplace_back(create_type(full_name, info.source_names));
    *type.mutable_unsupported()->mutable_reason() = info.status;
  }
  absl::c_sort(types, [](const intrinsic_proto::executive::BuilderType& a,
                         const intrinsic_proto::executive::BuilderType& b) {
    return a.full_name() < b.full_name();
  });
  return types;
}

// Returns a modified copy of the given file descriptor set optimized for use
// with the DebugString() methods from descriptor.h (which have a few quirks).
google::protobuf::FileDescriptorSet CreateFileDescriptorSetForPrinting(
    const google::protobuf::FileDescriptorSet& file_descriptor_set) {
  // protoc sets json_name explicitly for all fields even if the proto sources
  // don't specify it. Clear all json_names which are set to the default value
  // so that DebugString() does not print `[json_name = "..."]` after every
  // field definition.
  auto clear_default_json_name =
      [](const DescriptorVisitContext&,
         google::protobuf::FieldDescriptorProto& field) {
        if (field.json_name() == ToJsonName(field.name())) {
          field.clear_json_name();
        }
      };
  // DebugString() prints trailing comments below a definition where they look
  // like leading comments of the next definition. To avoid that, move trailing
  // comments to the end of the leading comments. Example:
  //
  // Original sources:
  //     // leading comment
  //     string foo = 1; // trailing comment
  //
  // DebugString() output without fixes:
  //     // leading comment
  //     string foo = 1;
  //     // trailing comment
  //
  // DebugString() output with fixes:
  //     // leading comment
  //     // trailing comment
  //     string foo = 1;
  auto append_trailing_to_leading_comments =
      [](const FileVisitContext&, google::protobuf::FileDescriptorProto& file) {
        for (google::protobuf::SourceCodeInfo::Location& location :
             *file.mutable_source_code_info()->mutable_location()) {
          if (!location.trailing_comments().empty()) {
            absl::StrAppend(location.mutable_leading_comments(),
                            location.trailing_comments());
            location.clear_trailing_comments();
          }
        }
      };
  google::protobuf::FileDescriptorSet result = file_descriptor_set;
  VisitFileDescriptorSet(result,
                         {.on_file = append_trailing_to_leading_comments,
                          .on_field = clear_default_json_name,
                          .on_extension = clear_default_json_name});
  return result;
}

// Re-generates the proto source code of the given message or enum type from the
// descriptors in the given pool. Expects that the underlying file descriptor
// set of the pool has been pre-processed with
// CreateFileDescriptorSetForPrinting() above.
absl::StatusOr<std::string> GenerateProtoSource(
    std::string_view full_name, const google::protobuf::DescriptorPool& pool) {
  google::protobuf::DebugStringOptions options;
  options.include_comments = true;
  const google::protobuf::FileDescriptor* file = nullptr;
  std::string definition;
  if (const google::protobuf::Descriptor* message =
          pool.FindMessageTypeByName(full_name);
      message != nullptr) {
    file = message->file();
    definition = message->DebugStringWithOptions(options);
  } else if (const google::protobuf::EnumDescriptor* enum_type =
                 pool.FindEnumTypeByName(full_name);
             enum_type != nullptr) {
    file = enum_type->file();
    definition = enum_type->DebugStringWithOptions(options);
  } else {
    INTR_RET_CHECK_FAIL() << "Type '" << full_name
                          << "' not found in merged pool for printing";
  }

  // Add a header line with file info. In particular, syntax/edition are
  // important to interpret the source code correctly. We need to copy to a
  // FileDescriptor*Proto* to get access to the required information.
  google::protobuf::FileDescriptorProto file_heading;
  file->CopyHeadingTo(&file_heading);
  std::string syntax;
  if (file_heading.syntax() == "editions") {
    syntax = absl::StrFormat("edition = \"%v\"", file_heading.edition());
  } else {
    syntax = absl::StrFormat("syntax = \"%s\"", file_heading.syntax().empty()
                                                    ? "proto2"
                                                    : file_heading.syntax());
  }
  return absl::StrCat("// File: ", file->name(), ", ", syntax, "\n\n",
                      definition);
}

// Assumes 'types' is sorted by full name so that we can use binary search.
const intrinsic_proto::executive::BuilderType* FindBuilderType(
    absl::Span<const intrinsic_proto::executive::BuilderType> types,
    std::string_view full_name) {
  const intrinsic_proto::executive::BuilderType* it = absl::c_lower_bound(
      types, full_name,
      [](const intrinsic_proto::executive::BuilderType& type,
         std::string_view full_name) { return type.full_name() < full_name; });
  if (it == types.end() || it->full_name() != full_name) {
    return nullptr;
  }
  return &*it;
}

// Appends to 'status' a hint listing the names in 'failed_symbol_lookups' which
// refer to unsupported types. Other names are ignored.
absl::Status AppendUnsupportedTypeHint(
    const absl::Status& status,
    const absl::btree_set<std::string>& failed_symbol_lookups,
    absl::Span<const intrinsic_proto::executive::BuilderType> types) {
  std::vector<std::string_view> unsupported_type_names;
  for (const std::string& symbol_name : failed_symbol_lookups) {
    const intrinsic_proto::executive::BuilderType* type =
        FindBuilderType(types, symbol_name);
    if (type != nullptr && type->has_unsupported()) {
      unsupported_type_names.push_back(symbol_name);
    }
  }
  if (unsupported_type_names.empty()) {
    return status;
  }
  const bool plural = unsupported_type_names.size() > 1;
  return absl::Status(
      status.code(),
      absl::StrCat(
          status.message(), plural ? " Types \"" : " Type \"",
          absl::StrJoin(unsupported_type_names, "\", \""),
          plural ? "\" are" : "\" is",
          " defined in the Solution but cannot be supported by the proto "
          "builder service; use GetBuilderType() to find out why in detail."));
}

}  // namespace

ProtoBuilderService::ProtoBuilderService(
    std::shared_ptr<intrinsic_proto::assets::v1::InstalledAssets::StubInterface>
        installed_assets_stub,
    absl::Duration poll_interval, const ClockInterface& clock,
    absl::AnyInvocable<void()> on_poll_done)
    : installed_assets_stub_(std::move(installed_assets_stub)),
      poll_interval_(poll_interval),
      on_poll_done_(std::move(on_poll_done)),
      clock_(clock) {
  static constexpr std::string_view kWellKnownTypesFileDescriptorSetFile =
      "intrinsic_runtime/intrinsic/proto_tools/builder/"
      "well_known_types_transitive_set_sci.proto.bin";

  // Load the well-known types file descriptor set from a file which has
  // file descriptors **with** source code info so that file descriptor sets
  // served to users can include comments for well-known types.
  absl::StatusOr<std::unique_ptr<LoadedDescriptorPool>> loaded_pool =
      LoadedDescriptorPool::LoadFromRunfiles(
          kWellKnownTypesFileDescriptorSetFile);
  CHECK_OK(loaded_pool);
  well_known_types_loaded_pool_ = std::move(*loaded_pool);

  // Manually register types from the well-known type file descriptor set that
  // should be exposed as well-known types.
  RegisterWellKnownType("google.protobuf.Any");
  RegisterWellKnownType("google.protobuf.BoolValue");
  RegisterWellKnownType("google.protobuf.BytesValue");
  RegisterWellKnownType("google.protobuf.DoubleValue");
  RegisterWellKnownType("google.protobuf.Duration");
  RegisterWellKnownType("google.protobuf.Empty");
  RegisterWellKnownType("google.protobuf.FloatValue");
  RegisterWellKnownType("google.protobuf.Int32Value");
  RegisterWellKnownType("google.protobuf.Int64Value");
  RegisterWellKnownType("google.protobuf.StringValue");
  RegisterWellKnownType("google.protobuf.Timestamp");
  RegisterWellKnownType("google.protobuf.UInt32Value");
  RegisterWellKnownType("google.protobuf.UInt64Value");
  RegisterWellKnownType("intrinsic_proto.Accel", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Array", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Point", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Pose", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Quaternion", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Twist", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Vector2", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Vector3", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.icon.CartesianLimits", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.icon.JointVec", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.perception.v1.CameraSetting", "v1");
  RegisterWellKnownType({{"intrinsic_proto.perception.v1.CaptureData", "v1"}});
  RegisterWellKnownType(
      {{"intrinsic_proto.perception.v1.PoseEstimateInRoot", "v1"}});
  RegisterWellKnownType(
      {{"intrinsic_proto.perception.v1.PoseEstimatorId", "v1"}});
  RegisterWellKnownType("intrinsic_proto.world.FrameReferenceByName",
                        kUnversioned);
  RegisterWellKnownType("intrinsic_proto.world.ObjectReference", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.world.ObjectReferenceByName",
                        kUnversioned);
  RegisterWellKnownType("intrinsic_proto.world.ObjectWorldUpdates",
                        kUnversioned);
  RegisterWellKnownType("intrinsic_proto.world.TransformNodeReference",
                        kUnversioned);
  RegisterWellKnownType("intrinsic_proto.world.TransformNodeReferenceByName",
                        kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Affine3d", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.Matrixd", kUnversioned);
  RegisterWellKnownType("intrinsic_proto.assets.Id", kUnversioned);

  // Files required in the well-known types file descriptor set which don't
  // themselves define a registered well-known type or are a dependency of a
  // registered well-known type.
  std::vector<std::string> additional_required_files = {
      "intrinsic/assets/proto/field_metadata.proto",
      "intrinsic/skills/proto/skill_parameter_metadata.proto",
      "intrinsic/assets/proto/v1/resolved_dependency.proto",
  };

  // Guard against having "unused" files in the well-known types file descriptor
  // set. E.g., an unrelated proto could have been included accidentally, or a
  // proto file could have been included in the file descriptor set without
  // registering a type from that file as a well-known type.
  CheckWellKnownTypesContainOnlyRequiredFiles(additional_required_files);
  CHECK_OK(UpdateMergedPool(/*skill_assets=*/{}));

  if (installed_assets_stub_ != nullptr) {
    polling_thread_ = intrinsic::Thread([this](StopToken stop_token) {
      PollingThreadMain(std::move(stop_token));
    });
  }
}

ProtoBuilderService::~ProtoBuilderService() {
  if (polling_thread_.joinable()) {
    polling_thread_.request_stop();
    polling_thread_.join();
  }
}

void ProtoBuilderService::PollingThreadMain(StopToken stop_token) {
  IdVersionsById cached_skill_id_versions;
  while (!stop_token.stop_requested()) {
    // Determine the next poll time before doing any work so that polls happen
    // at a fixed rate and so that advancing a fake clock in tests after
    // 'on_poll_done_' has been called reliably triggers the next poll.
    const absl::Time next_poll_time = clock_.Now() + poll_interval_;
    absl::Status status = UpdateMergedPoolWithInstalledSkills(
        stop_token, cached_skill_id_versions);
    if (!status.ok() && !absl::IsCancelled(status)) {
      LOG(ERROR) << "Failed to update merged descriptor pool: " << status;
    }
    if (on_poll_done_ != nullptr) {
      on_poll_done_();
    }
    SleepUntilWithStopToken(next_poll_time, stop_token, clock_);
  }
}

absl::Status ProtoBuilderService::UpdateMergedPoolWithInstalledSkills(
    const StopToken& stop_token, IdVersionsById& cached_skill_id_versions) {
  // List installed skill assets with a light-weight view first to see if
  // something has changed.
  INTR_ASSIGN_OR_RETURN(
      std::vector<intrinsic_proto::assets::v1::InstalledAsset>
          basic_skill_assets,
      CallListInstalledSkillAssets(
          *installed_assets_stub_,
          intrinsic_proto::catalog::ASSET_VIEW_TYPE_BASIC, stop_token));
  INTR_ASSIGN_OR_RETURN(IdVersionsById current_id_versions,
                        CollectIdVersionsById(basic_skill_assets));
  if (current_id_versions == cached_skill_id_versions) {
    return absl::OkStatus();
  }

  // List installed skill assets with a view that includes the file descriptor
  // set in the asset metadata.
  INTR_ASSIGN_OR_RETURN(
      std::vector<intrinsic_proto::assets::v1::InstalledAsset> skill_assets,
      CallListInstalledSkillAssets(
          *installed_assets_stub_,
          intrinsic_proto::catalog::ASSET_VIEW_TYPE_ALL_METADATA, stop_token));
  // Collect id_versions again, in theory they can have changed compared to the
  // first ListInstalledAssets call.
  INTR_ASSIGN_OR_RETURN(IdVersionsById new_id_versions,
                        CollectIdVersionsById(skill_assets));

  LOG(INFO) << "Updating merged pool with types from " << new_id_versions.size()
            << " skills, changes:\n  "
            << absl::StrJoin(
                   DescribeDiff(cached_skill_id_versions, new_id_versions),
                   "\n  ");

  // Update cached versions independent of merge success so that deterministic
  // merge failures on corrupt skill descriptors don't trigger repeated
  // ALL_METADATA fetches.
  cached_skill_id_versions = std::move(new_id_versions);

  if (absl::Status status = UpdateMergedPool(skill_assets); !status.ok()) {
    // The merging of skill file descriptor sets failed - this is unexpected. We
    // usually expect that types are omitted from the merged file descriptor set
    // if there simply are conflicts in the inputs. If the merging itself fails,
    // it likely means that the merging implementation could not handle
    // something in the input correctly even though the inputs were valid.
    // Continue at least with support for well-known types.
    INTR_RETURN_IF_ERROR(UpdateMergedPool(/*skill_assets=*/{}));
    INTR_RETURN_IF_ERROR(status) << "Falling back to well-known types only";
  }
  return absl::OkStatus();
}

absl::Status ProtoBuilderService::UpdateMergedPool(
    absl::Span<const intrinsic_proto::assets::v1::InstalledAsset>
        skill_assets) {
  INTR_ASSIGN_OR_RETURN(const SkillAssetsById skill_assets_by_id,
                        SkillAssetsToMap(skill_assets));
  INTR_ASSIGN_OR_RETURN(
      PartiallyMergeFileDescriptorSetsResult merge_result,
      CallPartiallyMergeFileDescriptorSets(
          well_known_types_loaded_pool_->file_descriptor_set(),
          skill_assets_by_id));
  std::vector<intrinsic_proto::executive::BuilderType> types =
      CreateBuilderTypes(merge_result, well_known_types_names_,
                         skill_assets_by_id);
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<LoadedDescriptorPool> pool_for_printing,
      LoadedDescriptorPool::Create(
          CreateFileDescriptorSetForPrinting(merge_result.merged_set)));
  INTR_ASSIGN_OR_RETURN(
      std::unique_ptr<LoadedDescriptorPool> pool,
      LoadedDescriptorPool::Create(std::move(merge_result.merged_set)));

  absl::MutexLock lock(mutex_);
  merged_pool_ = std::move(pool);
  merged_pool_for_printing_ = std::move(pool_for_printing);
  merged_pool_types_ = std::move(types);

  LOG(INFO) << "Merged pool updated (" << merge_result.merged_types.size()
            << " types, " << merge_result.omitted_types.size()
            << " types omitted because of conflicts).";

  return absl::OkStatus();
}

void ProtoBuilderService::RegisterWellKnownType(
    std::vector<std::pair<std::string_view, std::string_view>>
        full_names_and_display_versions) {
  // Check input
  {
    absl::flat_hash_set<std::string_view> names;
    absl::flat_hash_set<std::string_view> display_versions;
    for (const auto& [full_name, display_version] :
         full_names_and_display_versions) {
      const google::protobuf::Descriptor* descriptor =
          well_known_types_loaded_pool_->descriptor_pool()
              ->FindMessageTypeByName(full_name);

      CHECK(descriptor) << "Type " << full_name
                        << " not found in well-known types pool. Add "
                           "the corresponding proto file to the well-known "
                           "types file descriptor set.";

      names.insert(descriptor->name());
      display_versions.insert(display_version);
    }

    CHECK(names.size() == 1)
        << "All descriptors for different versions of the same type must have "
           "the same message name (but the package can differ). Got: {"
        << absl::StrJoin(names, ", ") << "}";
    CHECK(display_versions.size() == 1 || !display_versions.contains(""))
        << "Version display names for " << *names.begin()
        << " must not be empty (type has multiple versions)";
    CHECK(display_versions.size() == full_names_and_display_versions.size())
        << "All version display names for " << *names.begin()
        << " must be different (type has multiple versions)";
  }

  intrinsic_proto::executive::TypeWithVersions type;

  for (const auto& [full_name, display_version] :
       full_names_and_display_versions) {
    // We verified above that this descriptor exists.
    const google::protobuf::Descriptor* descriptor =
        well_known_types_loaded_pool_->descriptor_pool()->FindMessageTypeByName(
            full_name);
    CHECK(descriptor);

    well_known_types_.push_back(descriptor);
    well_known_types_names_.emplace(descriptor->full_name());

    // We verified above that all versions of this type have the same name, so
    // this only has an effect in the first loop iteration.
    type.set_display_name(descriptor->name());

    intrinsic_proto::executive::TypeVersion* version = type.add_versions();
    version->set_message_full_name(descriptor->full_name());
    version->set_display_version(display_version);
    version->set_file(descriptor->file()->name());
  }

  CHECK(absl::c_find_if(
            well_known_types_with_versions_,
            [&type](const intrinsic_proto::executive::TypeWithVersions& other) {
              return other.display_name() == type.display_name();
            }) == well_known_types_with_versions_.end())
      << "Duplicate type display name " << type.display_name();

  well_known_types_with_versions_.push_back(type);
}

namespace {

void AddFileAndTransitiveDependencies(
    const google::protobuf::FileDescriptor* file,
    absl::flat_hash_set<std::string>& files_set) {
  if (files_set.contains(file->name())) {
    return;
  }
  files_set.insert(std::string(file->name()));
  for (int i = 0; i < file->dependency_count(); ++i) {
    AddFileAndTransitiveDependencies(file->dependency(i), files_set);
  }
}

}  // namespace

void ProtoBuilderService::CheckWellKnownTypesContainOnlyRequiredFiles(
    const std::vector<std::string>& additional_required_files) const {
  absl::flat_hash_set<std::string> required_files;
  // For every registered well-known type we require its containing file and all
  // of its dependencies.
  for (const google::protobuf::Descriptor* descriptor : well_known_types_) {
    AddFileAndTransitiveDependencies(descriptor->file(), required_files);
  }
  // For every additionally required file we require the file itself and all of
  // its dependencies.
  for (const std::string& file_name : additional_required_files) {
    const google::protobuf::FileDescriptor* file =
        well_known_types_loaded_pool_->descriptor_pool()->FindFileByName(
            file_name);
    CHECK(file) << "File " << file_name
                << " not found in the well-known types file "
                   "descriptor set but it is required";
    AddFileAndTransitiveDependencies(file, required_files);
  }

  // All files present in the well-known types file descriptor set must be
  // required files.
  std::vector<std::string> file_names;
  CHECK(well_known_types_loaded_pool_->descriptor_db()->FindAllFileNames(
      &file_names));
  for (const std::string& file_name : file_names) {
    CHECK(required_files.contains(file_name))
        << "File " << file_name
        << " is in the well-known types file descriptor set but it is not "
           "required.";
  }
}

absl::Status ProtoBuilderService::CheckContainsOnlyWellKnownTypes(
    const google::protobuf::DescriptorProto& descriptor) {
  for (const google::protobuf::FieldDescriptorProto& field :
       descriptor.field()) {
    // This assumes that the descriptor is always a "top-level" descriptor
    // without nesting. In particular maps are not supported.
    if (field.type() == google::protobuf::FieldDescriptorProto::TYPE_MESSAGE) {
      absl::string_view full_name = field.type_name();
      if (absl::StartsWith(full_name, ".")) {
        full_name = full_name.substr(1);
      }
      if (!well_known_types_names_.contains(full_name)) {
        return absl::InvalidArgumentError(absl::StrFormat(
            "Message: '%s' has field '%s' with type '%s', which is "
            "not a well known type.",
            descriptor.name(), field.name(), full_name));
      }
    }
  }
  for (const google::protobuf::DescriptorProto& nested_type :
       descriptor.nested_type()) {
    INTR_RETURN_IF_ERROR(CheckContainsOnlyWellKnownTypes(nested_type));
  }
  return absl::OkStatus();
}

grpc::Status ProtoBuilderService::Compile(
    grpc::ServerContext* context,
    const intrinsic_proto::executive::ProtoCompileRequest* request,
    intrinsic_proto::executive::ProtoCompileResponse* response) {
  LOG(INFO) << "Compiling proto " << request->proto_filename();
  LOG_LINES(INFO, request->proto_schema());

  absl::MutexLock lock(mutex_);
  LoadedDescriptorPool& pool = *merged_pool_;

  absl::btree_set<std::string> failed_symbol_lookups;
  absl::StatusOr<google::protobuf::FileDescriptorSet> file_descriptor_set_or =
      CompileSchema(request->proto_filename(), request->proto_schema(),
                    pool.descriptor_db(), &failed_symbol_lookups);

  if (absl::IsInvalidArgument(file_descriptor_set_or.status())) {
    // Enrich error message if unsupported types were used in the schema (which
    // is the case if unsupported type names were unsuccessfully looked up
    // during compilation).
    // TODO(ferstl): Add full extended status(es) (="unsupported reasons") once
    // proto builder service returns extended statuses.
    file_descriptor_set_or =
        AppendUnsupportedTypeHint(file_descriptor_set_or.status(),
                                  failed_symbol_lookups, merged_pool_types_);
  }

  INTR_ASSIGN_OR_RETURN_GRPC(*response->mutable_file_descriptor_set(),
                             std::move(file_descriptor_set_or), _.LogError());

  return grpc::Status::OK;
}

grpc::Status ProtoBuilderService::Compose(
    grpc::ServerContext* context,
    const intrinsic_proto::executive::ProtoComposeRequest* request,
    intrinsic_proto::executive::ProtoComposeResponse* response) {
  LOG(INFO) << "Composing descriptor proto " << request->proto_filename();
  absl::flat_hash_set<std::string> message_names;
  for (const auto& desc : request->input_descriptor()) {
    if (message_names.contains(desc.name())) {
      return ToGrpcStatus(absl::InvalidArgumentError(
          absl::StrFormat("Messages must be unique, but message %s has been "
                          "found multiple times.",
                          desc.name())));
    }
    message_names.insert(desc.name());
    LOG_LINES(INFO, absl::StrCat(desc));
  }

  // request->proto_filename must not collide with a file name in the generated
  // pool
  const google::protobuf::FileDescriptor* request_file =
      well_known_types_loaded_pool_->descriptor_pool()->FindFileByName(
          request->proto_filename());
  if (request_file != nullptr) {
    return ToGrpcStatus(absl::InvalidArgumentError(absl::StrFormat(
        "The proto_filename '%s' is already in use by a built-in proto file. "
        "Please use another proto_filename.",
        request->proto_filename())));
  }

  for (const google::protobuf::DescriptorProto& input_descriptor :
       request->input_descriptor()) {
    INTR_RETURN_IF_ERROR_GRPC(
        CheckContainsOnlyWellKnownTypes(input_descriptor));
  }

  // Build a FileDescriptorProto by adding the given input descriptors.
  // In addition check that every input_descriptor can be imported and record
  // its imports as dependencies on the FileDescriptorProto
  google::protobuf::FileDescriptorProto file_descriptor_proto;
  file_descriptor_proto.set_syntax("proto3");
  file_descriptor_proto.set_name(request->proto_filename());
  file_descriptor_proto.set_package(request->proto_package());
  absl::flat_hash_set<std::string> imports;
  for (const google::protobuf::DescriptorProto& input_descriptor :
       request->input_descriptor()) {
    INTR_RETURN_IF_ERROR_GRPC(
        ResolveImports(input_descriptor,
                       *well_known_types_loaded_pool_->descriptor_pool(),
                       imports))
        .LogError();
    *file_descriptor_proto.add_message_type() = input_descriptor;
  }
  absl::c_move(imports, google::protobuf::RepeatedFieldBackInserter(
                            file_descriptor_proto.mutable_dependency()));
  google::protobuf::SimpleDescriptorDatabase descriptor_db;
  if (!descriptor_db.Add(file_descriptor_proto)) {
    return ToGrpcStatus(absl::InvalidArgumentError(absl::StrFormat(
        "Failed to add file descriptor '%s'", request->proto_filename())));
  }

  google::protobuf::MergedDescriptorDatabase merged_db(
      &descriptor_db, well_known_types_loaded_pool_->descriptor_db());
  DescriptorPoolErrorCollector error_collector;
  google::protobuf::DescriptorPool descriptor_pool(&merged_db,
                                                   &error_collector);

  // Get a FileDescriptor object from the FileDescriptorProto built above to
  // gather recursive dependencies
  const google::protobuf::FileDescriptor* file_descriptor =
      descriptor_pool.FindFileByName(request->proto_filename());
  if (file_descriptor == nullptr) {
    absl::Status status = absl::InvalidArgumentError(absl::StrFormat(
        "Failed to import proto '%s': %s", request->proto_filename(),
        error_collector.GetErrorsJoined()));
    LOG(ERROR) << status;
    return ToGrpcStatus(status);
  }

  // Record the FileDescriptor and its dependencies to built the transitively
  // closed descriptor set.
  INTR_ASSIGN_OR_RETURN_GRPC(
      *response->mutable_file_descriptor_set(),
      CreateFileDescriptorSetFromFileDescriptors({file_descriptor}),
      _.LogError());

  return grpc::Status::OK;
}

grpc::Status ProtoBuilderService::GetWellKnownTypes(
    grpc::ServerContext* context,
    const intrinsic_proto::executive::GetWellKnownTypesRequest* request,
    intrinsic_proto::executive::GetWellKnownTypesResponse* response) {
  for (const google::protobuf::Descriptor* descriptor : well_known_types_) {
    response->add_type_names(descriptor->full_name());
  }

  response->mutable_types_with_versions()->Add(
      well_known_types_with_versions_.begin(),
      well_known_types_with_versions_.end());

  *response->mutable_file_descriptor_set() =
      well_known_types_loaded_pool_->file_descriptor_set();
  return grpc::Status::OK;
}

namespace {

// Returns the given request without the fields which may differ between pages.
intrinsic_proto::executive::ListBuilderTypesRequest ToPageInvariantRequest(
    intrinsic_proto::executive::ListBuilderTypesRequest request) {
  request.clear_page_token();
  request.clear_page_size();
  return request;
}

absl::StatusOr<intrinsic_proto::executive::BuilderType> ProjectToView(
    const intrinsic_proto::executive::BuilderType& type,
    intrinsic_proto::executive::BuilderTypeView view,
    const google::protobuf::DescriptorPool& pool,
    const google::protobuf::DescriptorPool& pool_for_printing) {
  switch (view) {
    case intrinsic_proto::executive::BUILDER_TYPE_VIEW_UNSPECIFIED:
    case intrinsic_proto::executive::BUILDER_TYPE_VIEW_BASIC: {
      intrinsic_proto::executive::BuilderType basic_type;
      basic_type.set_full_name(type.full_name());
      if (type.has_supported()) {
        *basic_type.mutable_supported() = type.supported();
      } else {
        basic_type.mutable_unsupported();
      }
      return basic_type;
    }
    case intrinsic_proto::executive::BUILDER_TYPE_VIEW_DETAIL:
      return type;
    case intrinsic_proto::executive::BUILDER_TYPE_VIEW_FULL: {
      intrinsic_proto::executive::BuilderType full_type = type;
      if (type.has_supported()) {
        INTR_ASSIGN_OR_RETURN(
            *full_type.mutable_supported()->mutable_proto_source(),
            GenerateProtoSource(type.full_name(), pool_for_printing));
        const google::protobuf::FileDescriptor* file =
            pool.FindFileByName(type.supported().file());
        INTR_RET_CHECK(file != nullptr)
            << "File '" << type.supported().file() << "' of type '"
            << type.full_name() << "' not found in merged pool";
        INTR_ASSIGN_OR_RETURN(
            *full_type.mutable_supported()->mutable_file_descriptor_set(),
            CreateFileDescriptorSetFromFileDescriptors({file}));
      }
      return full_type;
    }
    default:
      return absl::InvalidArgumentError(
          absl::StrCat("Unsupported view: ", view));
  }
}

}  // namespace

grpc::Status ProtoBuilderService::GetBuilderType(
    grpc::ServerContext* /*context*/,
    const intrinsic_proto::executive::GetBuilderTypeRequest* request,
    intrinsic_proto::executive::BuilderType* response) {
  absl::MutexLock lock(mutex_);
  const intrinsic_proto::executive::BuilderType* type =
      FindBuilderType(merged_pool_types_, request->full_name());
  if (type == nullptr) {
    return ToGrpcStatus(absl::NotFoundError(
        absl::StrCat("Builder type '", request->full_name(), "' not found")));
  }
  INTR_ASSIGN_OR_RETURN_GRPC(
      *response,
      ProjectToView(*type, request->view(), *merged_pool_->descriptor_pool(),
                    *merged_pool_for_printing_->descriptor_pool()));
  return grpc::Status::OK;
}

grpc::Status ProtoBuilderService::ListBuilderTypes(
    grpc::ServerContext* /*context*/,
    const intrinsic_proto::executive::ListBuilderTypesRequest* request,
    intrinsic_proto::executive::ListBuilderTypesResponse* response) {
  static const PageSizeValidator kPageSizeValidator(/*default_size=*/1000,
                                                    /*max_size=*/10000);
  INTR_ASSIGN_OR_RETURN_GRPC(int page_size,
                             kPageSizeValidator.Run(request->page_size()));
  if (request->view() == intrinsic_proto::executive::BUILDER_TYPE_VIEW_FULL) {
    return ToGrpcStatus(absl::InvalidArgumentError(
        "BUILDER_TYPE_VIEW_FULL is not supported by ListBuilderTypes"));
  }

  // Use full names as page tokens rather than integer offsets. The builder
  // types are sorted by full name and this gives us slightly more correct
  // results (e.g., no duplicates) if the set of builder types changes between
  // requests.
  std::string start_after_full_name;
  if (!request->page_token().empty()) {
    INTR_ASSIGN_OR_RETURN_GRPC(
        intrinsic_proto::pagination::internal::PageToken page_token,
        page_token::Deopacify(request->page_token()));
    INTR_ASSIGN_OR_RETURN_GRPC(
        const intrinsic_proto::executive::ListBuilderTypesRequest
            page_token_request,
        page_token::RecoverRequest<
            intrinsic_proto::executive::ListBuilderTypesRequest>(page_token));
    if (!google::protobuf::util::MessageDifferencer::Equals(
            page_token_request, ToPageInvariantRequest(*request))) {
      return ToGrpcStatus(absl::InvalidArgumentError(
          "Request fields other than 'page_size' and 'page_token' must not "
          "change between pages"));
    }
    start_after_full_name = page_token.start_after_id();
  }

  absl::MutexLock lock(mutex_);

  // Copy types into response page, starting with the first type or, if there is
  // a page token, with the first type following 'start_after_full_name'.
  auto it = absl::c_upper_bound(
      merged_pool_types_, start_after_full_name,
      [](std::string_view start_after_full_name,
         const intrinsic_proto::executive::BuilderType& type) {
        return start_after_full_name < type.full_name();
      });
  for (; it != merged_pool_types_.end() && response->types_size() < page_size;
       ++it) {
    INTR_ASSIGN_OR_RETURN_GRPC(
        *response->add_types(),
        ProjectToView(*it, request->view(), *merged_pool_->descriptor_pool(),
                      *merged_pool_for_printing_->descriptor_pool()));
  }

  if (it != merged_pool_types_.end()) {
    INTR_ASSIGN_OR_RETURN_GRPC(
        std::string next_page_token,
        page_token::Opacify(
            ToPageInvariantRequest(*request),
            /*start_after_id=*/response->types().rbegin()->full_name()));
    response->set_next_page_token(std::move(next_page_token));
  }
  return grpc::Status::OK;
}

}  // namespace intrinsic::executive
