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

#include "intrinsic/scene/service/scene_object_exporter.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/cleanup/cleanup.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/struct.pb.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/scene/conversion/scene_object_to_glb.h"
#include "intrinsic/scene/conversion/user_data.h"
#include "intrinsic/scene/proto/v1/export.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/scene_object/scene_object_pbtxt.h"
#include "intrinsic/scene/sdf/scene_object_to_sdf.h"
#include "intrinsic/scene/sdf/scene_object_to_zipped_sdf.h"
#include "intrinsic/scene/util/scene_object_directory.h"
#include "intrinsic/scene/validate/scene_object_validation.h"
#include "intrinsic/util/archive/zip.h"
#include "intrinsic/util/file_helpers.h"
#include "intrinsic/util/proto/descriptors.h"
#include "intrinsic/util/status/status_macros.h"
#include "ortools/base/helpers.h"
#include "ortools/base/options.h"
#include "ortools/base/path.h"

namespace intrinsic {

namespace {

using ::intrinsic::CreateUniqueTempDir;
using ::intrinsic::ZipDirectory;
using ::intrinsic::geo::GeometryDeserializer;
using ::intrinsic::scene_object::FormatSceneObjectPbtxt;
using ::intrinsic::scene_object::SceneObjectToGlb;
using ::intrinsic::scene_object::SceneObjectToZippedSdf;
using ::intrinsic::scene_object::ValidateSceneObject;
using ::intrinsic::scene_object::WriteSceneObjectDirectory;
using ::intrinsic::sdf::SceneObjectToSdf;
using ::intrinsic::sdf::SceneObjectToSdfOptions;
using ::intrinsic_proto::scene_object::v1::ExportRequest;
using ::intrinsic_proto::scene_object::v1::ExportResponse;
using ::intrinsic_proto::scene_object::v1::SceneObject;
using scene_object::UserDataCanBeParsed;

// Exports `scene_object` as a zipped SceneObject textproto directory archive
// in `ExportResponse.zip_archive`, containing `scene_object.pbtxt` and
// `geometries/*` (without `file_descriptor_set.binpb`).
absl::StatusOr<ExportResponse> ExportTextprotoArchive(
    const SceneObject& scene_object,
    const GeometryDeserializer& geometry_deserializer,
    const google::protobuf::FileDescriptorSet* absl_nullable fds) {
  INTR_ASSIGN_OR_RETURN(const std::string temp_root,
                        CreateUniqueTempDir("export_textproto_archive"));
  const absl::Cleanup cleanup_temp_root = [&temp_root]() {
    std::error_code remove_error;
    std::filesystem::remove_all(temp_root, remove_error);
  };

  const std::string content_dir = file::JoinPath(temp_root, "content");
  INTR_RETURN_IF_ERROR(WriteSceneObjectDirectory(
      scene_object, &geometry_deserializer, content_dir, fds));
  // Omit `file_descriptor_set.binpb` from textproto export archives; callers
  // retain their own `fds` to parse custom `user_data` back.
  std::error_code remove_error;
  std::filesystem::remove(
      file::JoinPath(content_dir, "file_descriptor_set.binpb"), remove_error);
  if (remove_error) {
    return absl::InternalError(
        "Failed to remove file_descriptor_set.binpb from export directory.");
  }

  const std::string zip_path = file::JoinPath(temp_root, "export.zip");
  INTR_RETURN_IF_ERROR(ZipDirectory(content_dir, zip_path));

  ExportResponse response;
  INTR_RETURN_IF_ERROR(file::GetContents(
      zip_path, response.mutable_zip_archive(), file::Defaults()));
  return response;
}

}  // namespace

absl::StatusOr<ExportResponse> ExportSceneObject(
    const ExportRequest& request, const GeometryLibrary& geometry_library) {
  switch (request.format()) {
    case ExportRequest::EXPORT_FORMAT_SDF:
    case ExportRequest::EXPORT_FORMAT_GLB:
    case ExportRequest::EXPORT_FORMAT_TEXTPROTO:
      break;
    case ExportRequest::EXPORT_FORMAT_UNSPECIFIED:
    default:
      return absl::UnimplementedError(
          "Only SDF, GLB, and TEXTPROTO formats are currently supported.");
  }

  switch (request.input_case()) {
    case ExportRequest::kSceneObject:
      break;
    case ExportRequest::INPUT_NOT_SET:
    default:
      return absl::InvalidArgumentError(
          "Request does not contain SceneObject.");
  }

  const SceneObject& scene_object = request.scene_object().proto();
  INTR_RETURN_IF_ERROR(ValidateSceneObject(scene_object));

  if (request.format() == ExportRequest::EXPORT_FORMAT_GLB) {
    ExportResponse response;
    INTR_ASSIGN_OR_RETURN(*response.mutable_glb(),
                          SceneObjectToGlb(scene_object, geometry_library));
    return response;
  }

  if (request.format() == ExportRequest::EXPORT_FORMAT_TEXTPROTO) {
    SceneObject stripped_object;
    const SceneObject* absl_nonnull target_object = &scene_object;
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr;
    if (request.include_user_data()) {
      // Validate strictly against caller-supplied `fds` without implicitly
      // merging `google.protobuf.Struct`.
      INTR_RETURN_IF_ERROR(
          UserDataCanBeParsed(scene_object.user_data(), request.fds()));
      fds = &request.fds();
    } else {
      stripped_object = scene_object;
      stripped_object.clear_user_data();
      target_object = &stripped_object;
    }

    if (request.include_geometries()) {
      return ExportTextprotoArchive(*target_object,
                                    geometry_library.Deserializer(), fds);
    }
    INTR_ASSIGN_OR_RETURN(std::string textproto,
                          FormatSceneObjectPbtxt(*target_object, fds));
    ExportResponse response;
    response.set_textproto(std::move(textproto));
    return response;
  }

  google::protobuf::FileDescriptorSet fds;
  if (request.include_user_data()) {
    // Some SceneObject assets may not have fds set correctly. So always merge
    // fds for `Struct` (a known type) to prevent avoidable serialization
    // errors.
    fds = request.fds();
    MergeFileDescriptorSet<google::protobuf::Struct>(fds);
  }

  const SceneObjectToSdfOptions sdf_options = {
      .geometry_deserializer = &geometry_library.Deserializer(),
      .serialize_user_data = request.include_user_data(),
      .user_data_fds = fds,
  };

  if (request.include_geometries()) {
    ExportResponse response;
    INTR_ASSIGN_OR_RETURN(*response.mutable_zip_archive(),
                          SceneObjectToZippedSdf(scene_object, sdf_options));
    return response;
  }

  INTR_ASSIGN_OR_RETURN(std::string sdf_content,
                        SceneObjectToSdf(scene_object, sdf_options));
  ExportResponse response;
  response.set_sdf(std::move(sdf_content));
  return response;
}

}  // namespace intrinsic
