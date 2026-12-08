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

#ifndef INTRINSIC_SCENE_UTIL_SCENE_OBJECT_DIRECTORY_H_
#define INTRINSIC_SCENE_UTIL_SCENE_OBJECT_DIRECTORY_H_

#include <memory>

#include "absl/base/nullability.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/geometry/storage/geometry_deserializer.h"
#include "intrinsic/geometry/storage/geometry_library.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"

namespace intrinsic::scene_object {

// Holds a deserialized SceneObject directory and the GeometryLibrary rooted at
// its `geometries/` subdirectory.
struct SceneObjectDirectory {
  intrinsic_proto::scene_object::v1::SceneObject scene_object;
  std::unique_ptr<geo::GeometryLibrary> geometry_library;
};

// Loads a SceneObject directory from `<input_dir>/` containing
// `scene_object.pbtxt` and `geometries/<hash>` files resolved by a
// `GeometryLibrary` rooted at `<input_dir>/geometries`.
// When `fds` is non-null, resolves expanded `google.protobuf.Any`
// `user_data` entries using `*fds`.
absl::StatusOr<SceneObjectDirectory> ReadSceneObjectDirectory(
    absl::string_view input_dir,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

// Writes a SceneObject directory into `<output_dir>/`.
// When `source_geometries` is non-null, re-serializes referenced geometries and
// non-primitive or custom-renderable inline geometries into `geometries/<hash>`
// as `geo_ref` keys resolved relative to `<output_dir>/geometries`, while pure
// analytic primitives remain inline. When `source_geometries` is non-null,
// cached `generated_renderable` blobs on inline geometries (including nested
// inline provenance) and non-inline provenance are stripped.
// When `source_geometries` is null, updates `scene_object.pbtxt` in place.
// When `fds` is non-null, uses `*fds` only to validate and format expanded
// `user_data` in `scene_object.pbtxt`; `WriteSceneObjectDirectory` does not
// write `file_descriptor_set.binpb`.
absl::Status WriteSceneObjectDirectory(
    const intrinsic_proto::scene_object::v1::SceneObject& scene_object,
    const geo::GeometryDeserializer* absl_nullable source_geometries,
    absl::string_view output_dir,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_UTIL_SCENE_OBJECT_DIRECTORY_H_
