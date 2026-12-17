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

// Copyright 2026 Intrinsic Innovation LLC. All rights reserved.

#include "intrinsic/scene/scene_object/scene_object_pbtxt.h"

#include <string>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/descriptor_database.h"
#include "google/protobuf/message.h"
#include "google/protobuf/struct.pb.h"
#include "google/protobuf/text_format.h"
#include "intrinsic/scene/conversion/user_data.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/util/proto/descriptors.h"
#include "intrinsic/util/proto/dynamic_message_parser.h"
#include "intrinsic/util/proto/parse_text_proto.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::scene_object {
namespace {

using intrinsic::DynamicMessageParser;
using intrinsic::MergeFileDescriptorSet;
using intrinsic::MessageAndDeps;
using intrinsic::ParseTextProto;
using intrinsic::PopulateDescriptorDatabase;
using intrinsic_proto::scene_object::v1::SceneObject;

// Resolves `google.protobuf.Any` message types from `db` when printing
// expanded textproto.
class PoolTypeFinderByName final : public google::protobuf::TextFormat::Finder {
 public:
  explicit PoolTypeFinderByName(google::protobuf::DescriptorDatabase& db)
      : pool_(&db) {}

  const google::protobuf::Descriptor* FindAnyType(
      const google::protobuf::Message& /*message*/,
      const std::string& /*prefix*/, const std::string& name) const override {
    return pool_.FindMessageTypeByName(name);
  }

 private:
  google::protobuf::DescriptorPool pool_;
};

}  // namespace

google::protobuf::FileDescriptorSet BuildSceneObjectUserDataFds(
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  google::protobuf::FileDescriptorSet combined =
      fds != nullptr ? *fds : google::protobuf::FileDescriptorSet();
  MergeFileDescriptorSet<SceneObject>(combined);
  MergeFileDescriptorSet<google::protobuf::Struct>(combined);
  return combined;
}

absl::StatusOr<std::string> FormatSceneObjectPbtxt(
    const SceneObject& scene_object,
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  const google::protobuf::FileDescriptorSet combined_fds =
      BuildSceneObjectUserDataFds(fds);
  INTR_RETURN_IF_ERROR(
      UserDataCanBeParsed(scene_object.user_data(), combined_fds));
  google::protobuf::SimpleDescriptorDatabase db;
  INTR_RETURN_IF_ERROR(PopulateDescriptorDatabase(&db, combined_fds));
  const PoolTypeFinderByName finder(db);
  google::protobuf::TextFormat::Printer printer;
  printer.SetExpandAny(true);
  printer.SetFinder(&finder);
  std::string pbtxt;
  INTR_RET_CHECK(printer.PrintToString(scene_object, &pbtxt))
      << "Failed to print SceneObject to textproto.";
  return pbtxt;
}

absl::StatusOr<SceneObject> ParseSceneObjectPbtxt(
    absl::string_view pbtxt,
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  const google::protobuf::FileDescriptorSet combined_fds =
      BuildSceneObjectUserDataFds(fds);
  SceneObject scene_object;
  if (fds != nullptr) {
    INTR_ASSIGN_OR_RETURN(
        const MessageAndDeps dynamic_msg,
        DynamicMessageParser::ParseSingleTextProto(
            combined_fds, "intrinsic_proto.scene_object.v1.SceneObject",
            pbtxt));
    std::string serialized;
    INTR_RET_CHECK(dynamic_msg.message->SerializeToString(&serialized))
        << "Failed to serialize dynamically parsed SceneObject.";
    INTR_RET_CHECK(scene_object.ParseFromString(serialized))
        << "Failed to convert dynamically parsed SceneObject.";
  } else {
    INTR_ASSIGN_OR_RETURN(scene_object, ParseTextProto<SceneObject>(pbtxt));
  }
  INTR_RETURN_IF_ERROR(
      UserDataCanBeParsed(scene_object.user_data(), combined_fds));
  return scene_object;
}

}  // namespace intrinsic::scene_object
