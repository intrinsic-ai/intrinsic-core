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

#include "intrinsic/scene/scene_object/entity_type_label.h"

#include "absl/strings/string_view.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"

namespace intrinsic::scene_object {

using intrinsic_proto::scene_object::v1::Entity;

absl::string_view EntityTypeLabel(const Entity& entity) {
  switch (entity.entity_type_case()) {
    case Entity::kLink:
      return "link";
    case Entity::kFrame:
      return "frame";
    case Entity::kJoint:
      return "joint";
    case Entity::kSensor:
      return "sensor";
    case Entity::ENTITY_TYPE_NOT_SET:
      break;
  }
  return "unknown";
}

}  // namespace intrinsic::scene_object
