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

"""Contact stiffness values used in contact_stiffness.proto."""

import enum
import math

from intrinsic.manipulation.skills.force import contact_stiffness_pb2


class Preset(enum.IntEnum):
  """Contact stiffness values used in contact_stiffness.proto."""

  # Low contact stiffness is tuned for soft tools or surfaces. An example is a
  # suction gripper with rubber tip. Value is 5,000 N/m.
  LOW = 5000

  # Medium contact stiffness is tuned for hard tools combined with hard
  # surfaces. Work well in general. Value is 60,000 N/m.
  MEDIUM = 60000

  # High contact stiffness should be used with very stiff robots with a hard
  # tool, mounted in a very stiff workcell. Value is 100,000 N/m.
  HIGH = 100000

  @classmethod
  def from_proto(
      cls,
      proto: contact_stiffness_pb2.ContactStiffnessValues,
  ) -> "Preset":
    """Create a contact stiffness preset from the proto."""
    if proto == contact_stiffness_pb2.CONTACT_STIFFNESS_LOW:
      return Preset.LOW
    elif proto == contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM:
      return Preset.MEDIUM
    elif proto == contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH:
      return Preset.HIGH
    else:
      raise ValueError("Parameter contact_stiffness is not defined.")


def from_params(
    params: contact_stiffness_pb2.ContactStiffnessParams,
    min_stiffness: float = 0.0,
    max_stiffness: float = math.inf,
) -> float:
  """Resolves contact stiffness from skill params.

  Args:
    params: Move to contact skill params.
    min_stiffness: Minimum allowed contact stiffness.
    max_stiffness: Maximum allowed contact stiffness.

  Raises:
    ValueError: If the contact stiffness is not within the allowed range.

  Returns:
    Contact stiffness.
  """
  if (
      params.WhichOneof("contact_stiffness")
      == "mechanical_stiffness_at_contact"
  ):
    if (
        params.mechanical_stiffness_at_contact < min_stiffness
        or params.mechanical_stiffness_at_contact > max_stiffness
    ):
      raise ValueError(
          "Parameter mechanical_stiffness_at_contact is"
          f" {params.mechanical_stiffness_at_contact} N/m but must be"
          f" between {min_stiffness} and {max_stiffness} N/m."
      )
    return params.mechanical_stiffness_at_contact

  return Preset.from_proto(params.default_contact_stiffness).value
