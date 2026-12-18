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

#include <cstddef>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/types/span.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/proto_conversion.h"
#include "intrinsic/scene/proto/v1/entity.pb.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"
#include "intrinsic/scene/scene_object/entity_type_label.h"
#include "intrinsic/scene/scene_object/scene_object_view.h"

namespace intrinsic {
namespace scene_object {

namespace {

using SceneObject = intrinsic_proto::scene_object::v1::SceneObject;
using Entity = intrinsic_proto::scene_object::v1::Entity;

constexpr int kMaxPrintDepth = 1000;
constexpr int kIndentWidth = 3;

void AppendEntityLine(const Entity& entity, std::string& out) {
  const Pose3d parent_t_this =
      FromProtoNormalized(entity.parent_t_this()).value_or(Pose3d());
  const auto& translation = parent_t_this.translation();
  const auto& quaternion = parent_t_this.quaternion();
  absl::StrAppendFormat(
      &out, "%s \"%s\" ptt: (t: %.5g %.5g %.5g | o: %.5g %.5g %.5g %.5g)\n",
      EntityTypeLabel(entity), entity.name(), translation.x(), translation.y(),
      translation.z(), quaternion.x(), quaternion.y(), quaternion.z(),
      quaternion.w());
}

}  // namespace

std::string PrettyPrintSceneObject(const SceneObject& so) {
  absl::StatusOr<SceneObjectView> view = SceneObjectView::Create(so);
  if (!view.ok()) {
    return absl::StrFormat("Error printing scene object: %v\n", view.status());
  }

  std::string out = "\n";
  std::string prefix;

  struct StackFrame {
    absl::Span<const Entity* const> children;
    size_t next_child = 0;
  };
  std::vector<StackFrame> stack;

  auto visit = [&](const Entity& entity) {
    AppendEntityLine(entity, out);
    const absl::Span<const Entity* const> children =
        view->GetChildren(entity.name());
    if (children.empty()) {
      return;
    }
    if (static_cast<int>(stack.size()) >= kMaxPrintDepth) {
      out.append("...");
      return;
    }
    out.append(prefix);
    out.append("|\n");
    stack.push_back({.children = children, .next_child = 0});
  };

  visit(view->GetRootEntity());

  while (!stack.empty()) {
    StackFrame& frame = stack.back();
    if (frame.next_child > 0 && frame.next_child < frame.children.size()) {
      prefix.resize(prefix.size() - kIndentWidth);
      out.append(prefix);
      out.append("|\n");
    } else if (frame.next_child == frame.children.size()) {
      prefix.resize(prefix.size() - kIndentWidth);
      stack.pop_back();
      continue;
    }

    const Entity* child = frame.children[frame.next_child];
    const bool is_last = (frame.next_child + 1 == frame.children.size());
    ++frame.next_child;

    out.append(prefix);
    out.append("-- ");
    prefix.append(is_last ? "   " : "|  ");
    visit(*child);
  }

  return out;
}

}  // namespace scene_object
}  // namespace intrinsic
