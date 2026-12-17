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

#include "intrinsic/scene/scene_object/scene_object_pretty_printer.h"

#include <string>

#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/scene_object/scene_object_view.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace scene_object {

namespace {

using SceneObject = intrinsic_proto::scene_object::v1::SceneObject;
using Entity = intrinsic_proto::scene_object::v1::Entity;

details::SceneObjectTreeNode GetNodeForEntity(const Entity& entity,
                                              const SceneObjectView& view) {
  details::SceneObjectTreeNode result;
  result.name = entity.name();
  result.parent_t_this =
      FromProtoNormalized(entity.parent_t_this()).value_or(Pose3d());

  switch (entity.entity_type_case()) {
    case intrinsic_proto::scene_object::v1::Entity::kLink:
      result.type = "link";
      break;
    case intrinsic_proto::scene_object::v1::Entity::kFrame:
      result.type = "frame";
      break;
    case intrinsic_proto::scene_object::v1::Entity::kSensor:
      result.type = "sensor";
      break;
    case intrinsic_proto::scene_object::v1::Entity::kJoint:
      result.type = "joint";
      break;
    default:
      result.type = "<ERROR>";
      break;
  }

  for (const Entity* child : view.GetChildren(entity.name())) {
    result.children.push_back(GetNodeForEntity(*child, view));
  }

  return result;
}

}  // namespace

namespace details {

// We use the `precision` value in the spec to denote a bitfield of which
// parents have additional children to process, and the `width` value in the
// spec to denote the depth of the current node.
absl::FormatConvertResult<absl::FormatConversionCharSet::kString>
AbslFormatConvert(const SceneObjectTreeNode& node,
                  const absl::FormatConversionSpec& spec,
                  absl::FormatSink* sink) {
  auto translation = node.parent_t_this.translation();
  auto quaternion = node.parent_t_this.quaternion();
  absl::Format(
      sink, "%s \"%s\" ptt: (t: %.5g %.5g %.5g | o: %.5g %.5g %.5g %.5g)\n",
      node.type, node.name, translation.x(), translation.y(), translation.z(),
      quaternion.x(), quaternion.y(), quaternion.z(), quaternion.w());
  if (node.children.empty()) {
    return {true};
  }

  int depth = 0;
  if (spec.width() > 0) {
    depth = spec.width();
  }

  // Make sure we don't exhaust our bitfield
  if (depth >= 30) {
    sink->Append("...");
    return {true};
  }

  int depth_mask = 0;
  if (spec.precision() > 0) {
    depth_mask = spec.precision();
  }

  // The depth mask is a bitfield where a bit is set if there are additional
  // children at that level of depth. This means that there shouldn't be more
  // than `depth` bits set.
  if (~((1 << depth) - 1) & depth_mask) {
    return {false};
  }

  std::string prefix = "";
  for (int i = 0; i < depth; ++i) {
    if ((depth_mask & (1 << i)) != 0) {
      prefix += "|  ";
    } else {
      prefix += "   ";
    }
  }

  sink->Append(prefix);
  sink->Append("|\n");

  for (int child = 0; child < node.children.size() - 1; ++child) {
    absl::Format(sink, "%s-- %*.*s", prefix, depth + 1,
                 depth_mask | (1 << depth), node.children[child]);
    absl::Format(sink, "%s|\n", prefix);
  }
  absl::Format(sink, "%s-- %*.*s", prefix, depth + 1, depth_mask,
               node.children.back());

  return {true};
}

}  // namespace details

absl::StatusOr<details::SceneObjectTreeNode>
SceneObjectPrettyPrinter::GetRootEntityNode() const {
  INTR_ASSIGN_OR_RETURN(const SceneObjectView view,
                        SceneObjectView::Create(GetSceneObject()));
  return GetNodeForEntity(view.GetRootEntity(), view);
}

std::string PrettyPrintSceneObject(const SceneObject& so) {
  class SceneObjectAdapter : public SceneObjectPrettyPrinter {
   public:
    explicit SceneObjectAdapter(const SceneObject& so) : so_(so) {}
    const SceneObject& GetSceneObject() const override { return so_; }
    const SceneObject& so_;
  } adapter(so);
  return absl::StrFormat("%v", adapter);
}

}  // namespace scene_object
}  // namespace intrinsic
