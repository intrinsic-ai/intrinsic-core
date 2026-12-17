# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Helpers for producing formatted text output."""

from __future__ import annotations

import dataclasses


@dataclasses.dataclass
class TreeNode:
  """A node of a tree which can be formatted as text.

  Attributes:
    text: Text of the node. Can span multiple lines.
    text_above: Text shown above the node, e.g., a comment. Can span multiple
      lines. Nothing is shown if empty.
    children: The child nodes.
  """

  text: str
  text_above: str = ""
  children: list[TreeNode] = dataclasses.field(default_factory=list)

  def format(self) -> str:
    """Formats the tree rooted at this node.

    The tree structure is drawn with Unicode box-drawing characters, e.g.:

    ```
    text above root
    root
    ├─ child 1
    │  │  text above grandchild
    │  └─ grandchild first line
    │     grandchild second line
    └─ child 2
    ```

    Returns:
      The formatted tree as a multi-line string without a trailing newline.
    """
    lines = [*self.text_above.splitlines(), *self.text.splitlines()]
    self._append_children_lines(lines, prefix="")
    return "\n".join(line.rstrip() for line in lines)

  def _append_children_lines(self, lines: list[str], prefix: str):
    for i, child in enumerate(self.children):
      is_last = i == len(self.children) - 1
      lines.extend(
          prefix + "│  " + line for line in child.text_above.splitlines()
      )
      first_line, *other_lines = child.text.splitlines() or [""]
      lines.append(prefix + ("└─ " if is_last else "├─ ") + first_line)
      child_prefix = prefix + ("   " if is_last else "│  ")
      lines.extend(child_prefix + line for line in other_lines)
      child._append_children_lines(  # pylint: disable=protected-access
          lines, child_prefix
      )
