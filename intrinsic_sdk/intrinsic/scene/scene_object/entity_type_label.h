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

#ifndef INTRINSIC_SCENE_SCENE_OBJECT_ENTITY_TYPE_LABEL_H_
#define INTRINSIC_SCENE_SCENE_OBJECT_ENTITY_TYPE_LABEL_H_

#include "absl/strings/string_view.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"

namespace intrinsic::scene_object {

// Returns the lowercase entity type label (`"link"`, `"frame"`, `"joint"`, or
// `"sensor"`) for `entity`, or `"unknown"` when `entity_type` is unset or
// unrecognized.
absl::string_view EntityTypeLabel(
    const intrinsic_proto::scene_object::v1::Entity& entity);

}  // namespace intrinsic::scene_object

#endif  // INTRINSIC_SCENE_SCENE_OBJECT_ENTITY_TYPE_LABEL_H_
