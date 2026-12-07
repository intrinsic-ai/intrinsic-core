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

#ifndef INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PBTXT_H_
#define INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PBTXT_H_

#include <string>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"

namespace intrinsic::scene_object {

// Returns a `FileDescriptorSet` containing `SceneObject`,
// `google.protobuf.Struct`, their transitive dependencies, and any files from
// `*fds` when `fds` is non-null.
google::protobuf::FileDescriptorSet BuildSceneObjectUserDataFds(
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

// Formats `scene_object` as textproto with `google.protobuf.Any` entries
// expanded using `SceneObject`, `google.protobuf.Struct`, and optional `*fds`.
// Returns an error if any `user_data` entry cannot be unpacked with those
// descriptors or if textproto printing fails.
absl::StatusOr<std::string> FormatSceneObjectPbtxt(
    const intrinsic_proto::scene_object::v1::SceneObject& scene_object,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

// Parses `pbtxt` into a `SceneObject` and verifies that all `user_data`
// entries can be unpacked with `SceneObject`, `google.protobuf.Struct`, and
// optional `*fds`. When `fds` is non-null, resolves expanded
// `google.protobuf.Any` entries against those descriptors instead of
// compiled-in types.
absl::StatusOr<intrinsic_proto::scene_object::v1::SceneObject>
ParseSceneObjectPbtxt(
    absl::string_view pbtxt,
    const google::protobuf::FileDescriptorSet* absl_nullable fds = nullptr);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PBTXT_H_
