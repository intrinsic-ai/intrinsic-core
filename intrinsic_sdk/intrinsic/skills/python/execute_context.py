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

"""ExecuteContext for calls to Skill.execute."""

import abc
from collections.abc import Mapping

# isort: off

from intrinsic.geometry.proto import geometry_service_pb2_grpc

# isort: on
from intrinsic.resources.proto import resource_handle_pb2
from intrinsic.skills.python import skill_canceller
from intrinsic.skills.python import skill_logging_context
from intrinsic.world.python import object_world_client


class ExecuteContext(abc.ABC):
  """Provides extra metadata and functionality for a Skill.execute call.

  It is provided by the skill service to a skill and allows access to the world
  and other services that a skill may use.

  ExecuteContext helps support cooperative skill cancellation via `canceller`.
  When a cancellation request is received, the skill should:
  1) stop as soon as possible and leave resources in a safe and recoverable
     state;
  2) raise SkillCancelledError.

  Attributes:
    canceller: Supports cooperative cancellation of the skill.
    context_id: A unique identifier shared across all interactions with the
      Skill for a single activation of a Skill node in a Process (including any
      preparation, planning, or execution calls).
    logging_context: The skill's logging context.
    object_world: A client for interacting with the object world.
    resource_handles: A map of resource names to handles.
  """

  @property
  @abc.abstractmethod
  def canceller(self) -> skill_canceller.SkillCanceller:
    pass

  @property
  @abc.abstractmethod
  def context_id(self) -> str:
    pass


  @property
  @abc.abstractmethod
  def geometry_service(self) -> geometry_service_pb2_grpc.GeometryServiceStub:  # pylint: disable=g-missing-from-attributes
    pass



  @property
  @abc.abstractmethod
  def logging_context(self) -> skill_logging_context.SkillLoggingContext:
    pass

  @property
  @abc.abstractmethod
  def object_world(self) -> object_world_client.ObjectWorldClient:
    pass

  @property
  @abc.abstractmethod
  def resource_handles(
      self,
  ) -> Mapping[str, resource_handle_pb2.ResourceHandle]:
    pass
