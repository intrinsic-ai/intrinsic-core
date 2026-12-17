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

#ifndef INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PRETTY_PRINTER_H_
#define INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PRETTY_PRINTER_H_

#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/scene/proto/v1/scene_object.pb.h"

namespace intrinsic {
namespace scene_object {

namespace details {

struct SceneObjectTreeNode {
  std::string name;
  std::string type;
  Pose3d parent_t_this;
  std::vector<SceneObjectTreeNode> children;

  friend absl::FormatConvertResult<absl::FormatConversionCharSet::kString>
  AbslFormatConvert(const SceneObjectTreeNode& node,
                    const absl::FormatConversionSpec& spec,
                    absl::FormatSink* sink);
};

}  // namespace details

class SceneObjectPrettyPrinter {
 public:
  virtual ~SceneObjectPrettyPrinter() = default;

  template <typename Sink>
  friend void AbslStringify(Sink& sink, const SceneObjectPrettyPrinter& pp) {
    absl::StatusOr<details::SceneObjectTreeNode> tree_node =
        pp.GetRootEntityNode();
    if (tree_node.ok()) {
      absl::Format(&sink, "\n%s", *tree_node);
    } else {
      absl::Format(&sink, "Error printing scene object: %v\n",
                   tree_node.status());
    }
  }

  virtual const intrinsic_proto::scene_object::v1::SceneObject& GetSceneObject()
      const = 0;

 private:
  absl::StatusOr<details::SceneObjectTreeNode> GetRootEntityNode() const;
};

std::string PrettyPrintSceneObject(
    const intrinsic_proto::scene_object::v1::SceneObject& so);

}  // namespace scene_object
}  // namespace intrinsic

#endif  // INTRINSIC_SCENE_SCENE_OBJECT_SCENE_OBJECT_PRETTY_PRINTER_H_
