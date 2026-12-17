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

"""Lightweight Python wrapper around the proto builder service."""

from __future__ import annotations

from collections.abc import Iterable
import dataclasses
import enum
import re
import typing
from typing import Any
from typing import cast
from typing import Literal
import uuid

from google.protobuf import descriptor
from google.protobuf import descriptor_pb2
from google.protobuf import message as protobuf_message
import grpc

from intrinsic.assets import id_utils
from intrinsic.executive.proto import proto_builder_pb2
from intrinsic.executive.proto import proto_builder_pb2_grpc
from intrinsic.solutions import blackboard_value
from intrinsic.solutions import cel
from intrinsic.solutions import errors as solutions_errors
from intrinsic.solutions import provided
from intrinsic.solutions import utils
from intrinsic.solutions.internal import skill_utils
from intrinsic.solutions.internal import text_formatting
from intrinsic.util.grpc import error_handling
from intrinsic.util.proto import descriptors
from intrinsic.util.status import extended_status_pb2
from intrinsic.util.status import status_exception

_DEFAULT_PARAM_MSG_NAME = "Params"
_DEFAULT_RETURN_MSG_NAME = "ReturnValue"

# Expected to be filled with a UUID (32 hex digits without '-' separators).
_UNIQUE_MAIN_PROTO_FILENAME_PATTERN = "gen/sbl_%s/node.proto"
# Matches file names generated with the above pattern.
_UNIQUE_MAIN_PROTO_FILENAME_REGEX = re.compile(
    r"gen/sbl_[0-9A-Fa-f]{32}/node.proto"
)

_RESOLVED_DEPENDENCY_FILE = (
    "intrinsic/assets/proto/v1/resolved_dependency.proto"
)
_RESOLVED_DEPENDENCY_TYPE = "intrinsic_proto.assets.v1.ResolvedDependency"

_FIELD_METADATA_FILE = "intrinsic/assets/proto/field_metadata.proto"
_FIELD_METADATA_OPTION = "intrinsic_proto.assets.field_metadata"


def _generate_proto_filename_and_package() -> tuple[str, str]:
  filename = _UNIQUE_MAIN_PROTO_FILENAME_PATTERN % uuid.uuid4().hex
  package = filename.rpartition("/")[0].replace("/", ".")
  return filename, package


def _is_generated_proto_filename(filename: str):
  return re.match(_UNIQUE_MAIN_PROTO_FILENAME_REGEX, filename)


def _is_generated_signature(signature: Signature) -> bool:
  """Indicates whether the signature is a generated signature.

  Returns True if the given signature can be assumed to have been generated with
  the ProtoBuilder class (see ProtoBuilder.create_signature() and
  ProtoBuilder.create_signature_with_args()).
  """

  for file in signature.file_descriptor_set.file:
    if _is_generated_proto_filename(file.name):
      return True
  return False


def _to_type_name(
    type_object: str | BuilderType | type[skill_utils.MessageWrapper],
) -> str:
  if isinstance(type_object, str):
    return type_object
  if isinstance(type_object, BuilderType):
    return type_object.full_name
  if isinstance(type_object, type) and issubclass(
      type_object, skill_utils.MessageWrapper
  ):
    return type_object.wrapped_type.DESCRIPTOR.full_name
  raise TypeError(
      "Expected a type name (str), a BuilderType or a MessageWrapper class, got"
      f" {type_object!r}"
  )


class _TypeFromArg(enum.Enum):
  TYPE_FROM_ARG = enum.auto()

  def __repr__(self) -> str:
    return "TYPE_FROM_ARG"


# Sentinel value for triggering type inference from an argument.
TYPE_FROM_ARG = _TypeFromArg.TYPE_FROM_ARG


def _as_blackboard_value_or_raise(arg: Any) -> blackboard_value.BlackboardValue:
  if not isinstance(arg, blackboard_value.BlackboardValue):
    raise ValueError(
        f"TYPE_FROM_ARG requires 'arg' to be a BlackboardValue, got {arg!r}"
    )
  return arg


def _infer_field_type_from_arg(arg: Any) -> tuple[str, bool]:
  bb_value = _as_blackboard_value_or_raise(arg)
  if bb_value.is_toplevel_value:
    is_repeated = False
    return (
        cast(descriptor.Descriptor, bb_value.value_type.DESCRIPTOR).full_name,
        is_repeated,
    )
  if _is_map_field(bb_value.field_descriptor):
    if bb_value.is_repeated:
      raise ValueError(
          f"'{bb_value.value_access_path()}' refers to a map field. Use"
          " MapFieldSpec for map fields."
      )
    # Blackboard value references a map value (not the entire map field).
    map_entry_type = bb_value.field_descriptor.message_type
    return (
        _format_field_type(map_entry_type.fields_by_name["value"]),
        bb_value.is_repeated,
    )
  # Blackboard value references a regular or repeated field (but not a map) as a
  # whole .
  return _format_field_type(bb_value.field_descriptor), bb_value.is_repeated


def _infer_map_types_from_arg(arg: Any) -> tuple[str, str]:
  bb_value = _as_blackboard_value_or_raise(arg)
  if (
      bb_value.is_toplevel_value
      or not _is_map_field(bb_value.field_descriptor)
      or not bb_value.is_repeated
  ):
    raise ValueError(
        f"'{bb_value.value_access_path()}' does not refer to a map field"
    )
  # Blackboard value references a map field as a whole.
  map_entry_type = bb_value.field_descriptor.message_type
  return (
      _format_field_type(map_entry_type.fields_by_name["key"]),
      _format_field_type(map_entry_type.fields_by_name["value"]),
  )


@dataclasses.dataclass(kw_only=True, frozen=True)
class FieldSpecBase:
  """Base class for all field specs.

  Attributes:
    name: Name of the field in the message.
    number: Number of the field in the message. To ensure backwards
      compatibility and follow Protobuf best practices always use new field
      numbers and never reuse field numbers, e.g., of removed fields.
    description: Description of the field. Can be a multi-line string.
  """

  name: str
  number: int
  description: str = ""

  def __new__(cls, *args, **kwargs):
    del args, kwargs  # unused
    if cls == FieldSpecBase:
      raise TypeError("Cannot instantiate abstract class.")
    return super().__new__(cls)

  def __post_init__(self):
    if self.number is not None and self.number <= 0:
      raise ValueError("Field numbers must be positive")


@dataclasses.dataclass(kw_only=True, frozen=True)
class FieldSpec(FieldSpecBase):
  """Specifies a singular or repeated field in a proto message.

  Attributes:
    type: Proto type name as it would appear in a .proto file. Can be a scalar
      value type (see https://protobuf.dev/programming-guides/proto3/#scalar) or
      the full name of a supported message or enum type (see
      ProtoBuilder.list_types()). Use TYPE_FROM_ARG to infer the type from
      'arg', which must then be a BlackboardValue. In that case, 'repeated' is
      also inferred. Always a type name (str) after construction.
    repeated: True if the field should be repeated (cannot be combined with
      'optional'). Do not set explicitly when using 'type=TYPE_FROM_ARG'.
    optional: True if the field should be optional (cannot be combined with
      'repeated').
    unit: Unit of the field (e.g., "m" for meters or "rad" for radian). If
      empty, the field is treated as unitless.
    is_icon2_position_part: True if the field holds an Icon2PositionPart
      reference. This can be used to designate a particular field in the UI that
      should be used to select a part name.
    is_installed_scene_object_asset: True if a field of type
      "intrinsic_proto.assets.Id" holds an installed scene object asset. This
      can be used to designate a particular field in the UI that should be used
      to select a scene object asset.
    arg: Value or parameter assignment to be applied to this field (see
      Signature.with_args() for a of list accepted values). Passing arguments is
      only applicable in some contexts, in other contexts setting this will
      cause an error.
  """

  type: str | BuilderType | type[skill_utils.MessageWrapper] | _TypeFromArg
  repeated: bool = False
  optional: bool = False

  # Attributes for field metadata
  unit: str = ""
  is_icon2_position_part: bool = False
  is_installed_scene_object_asset: bool = False

  arg: Any | provided.ParamAssignment | None = None

  def __post_init__(self):
    super().__post_init__()
    # The dataclass is frozen, so object.__setattr__() is needed.
    if self.type is TYPE_FROM_ARG:
      type_name, repeated = _infer_field_type_from_arg(self.arg)
      # This check unfortunately only works if the user explicitly sets
      # 'repeated=True'. Otherwise, if 'self.repeated' is False (the default
      # value), we cannot tell if the user set a value explicitly.
      if self.repeated and not repeated:
        raise ValueError(
            "'repeated' cannot be True if 'arg' does not refer to a repeated"
            " field"
        )
      object.__setattr__(self, "type", type_name)
      object.__setattr__(self, "repeated", repeated)
    else:
      object.__setattr__(self, "type", _to_type_name(self.type))
    if self.repeated and self.optional:
      raise ValueError(
          "A field cannot be repeated and optional at the same time"
      )
    if any(c.isspace() for c in str(self.type)):
      raise ValueError(f"Field type '{self.type}' cannot contain whitespace")
    if str(self.type).startswith("map<"):
      raise ValueError(
          f"FieldSpec cannot be used for map type '{self.type}'. "
          "Use MapFieldSpec instead."
      )
    if self.type == _RESOLVED_DEPENDENCY_TYPE:
      raise ValueError(
          f"FieldSpec cannot be used for {_RESOLVED_DEPENDENCY_TYPE}. "
          "Use DependencySpec instead."
      )
    if (
        self.is_installed_scene_object_asset
        and self.type != "intrinsic_proto.assets.Id"
    ):
      raise ValueError(
          "'is_installed_scene_object_asset' can only be set for fields of type"
          " 'intrinsic_proto.assets.Id' (type is '{self.type}')"
      )

  @property
  def has_field_metadata(self) -> bool:
    return (
        bool(self.unit)
        or self.is_icon2_position_part
        or self.is_installed_scene_object_asset
    )


@dataclasses.dataclass(kw_only=True, frozen=True)
class MapFieldSpec(FieldSpecBase):
  """Specifies a map field in a proto message.

  Attributes:
    key_type: Proto type name for the key as it would appear in a .proto file.
      Must be a scalar value type except float, double, and bytes (see
      https://protobuf.dev/programming-guides/proto3/#scalar).
      Use TYPE_FROM_ARG for both 'key_type' and 'value_type' to infer them from
      'arg', which must then be a BlackboardValue referring to a map field.
      Always a type name (str) after construction.
    value_type: Proto type name for the value as it would appear in a .proto
      file. Can be a scalar value type (see
      https://protobuf.dev/programming-guides/proto3/#scalar) or the full name
        of a supported message or enum type (see ProtoBuilder.list_types()).
        Always a type name (str) after construction.
    arg: Value or parameter assignment to be applied to this field (see
      Signature.with_args() for a of list accepted values). Passing arguments is
      only applicable in some contexts, in other contexts setting this will
      cause an error.
  """

  key_type: str | _TypeFromArg
  value_type: (
      str | BuilderType | type[skill_utils.MessageWrapper] | _TypeFromArg
  )
  arg: Any | provided.ParamAssignment | None = None

  def __post_init__(self):
    super().__post_init__()
    # The dataclass is frozen, so object.__setattr__() is needed.
    if self.key_type is TYPE_FROM_ARG or self.value_type is TYPE_FROM_ARG:
      if (
          self.key_type is not TYPE_FROM_ARG
          or self.value_type is not TYPE_FROM_ARG
      ):
        raise ValueError(
            "'key_type' and 'value_type' must both be TYPE_FROM_ARG or neither"
        )
      key_type, value_type = _infer_map_types_from_arg(self.arg)
      object.__setattr__(self, "key_type", key_type)
      object.__setattr__(self, "value_type", value_type)
    else:
      object.__setattr__(self, "value_type", _to_type_name(self.value_type))
    if any(c.isspace() for c in str(self.key_type)):
      raise ValueError(f"Key type '{self.key_type}' cannot contain whitespace")
    if any(c.isspace() for c in str(self.value_type)):
      raise ValueError(
          f"Value type '{self.value_type}' cannot contain whitespace"
      )


@dataclasses.dataclass(kw_only=True, frozen=True)
class DependencySpec(FieldSpecBase):
  """Specifies a ResolvedDependency field in a proto message.

  Attributes:
    repeated: True if the field should be repeated (cannot be combined with
      'optional').
    optional: True if the field should be optional (cannot be combined with
      'repeated').
    requires: List of interface URIs which the dependency (instance or Asset)
      must provide. For example
      "grpc://intrinsic_proto.motion_planning.MotionPlannerService" or
      "data://intrinsic_proto.perception.v1.PoseEstimationConfig".
    requires_object: True if an an object from the world is required to satisfy
      this dependency.
  """

  repeated: bool = False
  optional: bool = False

  # Attributes for dependency requirements
  requires: list[str] = dataclasses.field(default_factory=lambda: [])
  requires_object: bool = False

  def __post_init__(self):
    super().__post_init__()
    if self.repeated and self.optional:
      raise ValueError(
          "A dependency field cannot be repeated and optional at the same time"
      )
    if not self.requires and not self.requires_object:
      raise ValueError(
          "A dependency field needs to have at least one requirement (via"
          " 'requires' or 'requires_object')"
      )


@dataclasses.dataclass(kw_only=True, frozen=True)
class MessageSpec:
  """Specifies a proto message.

  Attributes:
    fields: The fields in the proto message.
  """

  fields: list[FieldSpec | MapFieldSpec | DependencySpec]


class Signature:
  """Represents the signature of a skill, process or Python script node.

  Attributes:
    parameter_message_full_name: Full type name of the parameter message. Empty
      means "no parameters".
    return_value_message_full_name: Full type name of the return value message.
      Empty means "no return value".
    file_descriptor_set: File descriptor set containing a main file which
      defines the parameter and return value messages and all required
      dependencies. Always set but can be empty (=list of file descriptors is
      empty) if there is no parameter and no return value message.
  """

  parameter_message_full_name: str
  return_value_message_full_name: str
  file_descriptor_set: descriptor_pb2.FileDescriptorSet

  def __init__(
      self,
      *,
      parameter_message_full_name: str = "",
      return_value_message_full_name: str = "",
      file_descriptor_set: descriptor_pb2.FileDescriptorSet | None = None,
  ):
    if parameter_message_full_name or return_value_message_full_name:
      if file_descriptor_set is None:
        raise ValueError(
            "'file_descriptor_set' is required if 'parameter_message_full_name'"
            " or 'return_value_message_full_name' is set"
        )
      self.file_descriptor_set = file_descriptor_set
    else:
      self.file_descriptor_set = (
          file_descriptor_set
          if file_descriptor_set is not None
          else descriptor_pb2.FileDescriptorSet()
      )
    self.parameter_message_full_name = parameter_message_full_name
    self.return_value_message_full_name = return_value_message_full_name

  def with_args(self, **kwargs) -> SignatureWithArgs:
    """Adds a parameter message and/or parameter assignments to the signature.

    The parameter message and/or parameter assignments are created from the
    given key-value pairs (similar to skill constructors). The keys are the
    field names of the parameter message and each value can be one of:

     - A Python value matching the scalar type of the corresponding field
     - A proto message matching the message type of the corresponding field
     - A provided.ParamAssignment (= BlackboardValue or CelExpression) for
       dynamically assigning a value from the blackboard during process
       execution

    Args:
      **kwargs: Arguments matching the fields of the parameter message.

    Returns:
      A SignatureWithArgs instance with the applied arguments.
    """
    if not self.parameter_message_full_name:
      if kwargs:
        raise ValueError(
            "Cannot apply arguments to a signature without parameters"
        )
      return SignatureWithArgs(
          signature=self,
          params_message=None,
          blackboard_params={},
      )

    params_message = skill_utils.create_message_from_file_descriptor_set(
        self.file_descriptor_set, self.parameter_message_full_name
    )
    blackboard_params = {}
    consumed = skill_utils.set_params(params_message, blackboard_params, kwargs)

    unconsumed = set(kwargs) - set(consumed)
    if unconsumed:
      # A TypeError on unsupported kwargs is idiomatic Python.
      raise TypeError(f"Unexpected keyword arguments: {sorted(unconsumed)}")

    return SignatureWithArgs(
        signature=self,
        params_message=params_message,
        blackboard_params=blackboard_params,
    )

  def create_params_message(self, **kwargs) -> protobuf_message.Message:
    """Creates a parameter message for the signature.

    The parameter message is created from the given key-value pairs (similar to
    skill constructors). The keys are the field names of the parameter message
    and each value can be one of:

     - A Python value matching the scalar type of the corresponding field
     - A proto message matching the message type of the corresponding field

    The values must be fixed values, so provided.ParamAssignment values (=
    BlackboardValue or CelExpression) for dynamically assigning a value from the
    blackboard are not supported.

    This method can be used, e.g., to create a fixed parameter message for
    testing a behavior tree with parameters:

    ```
    params = behavior_tree.get_signature().create_params_message(x=42)
    solution.executive.run(behavior_tree, parameters=params)
    ```

    Args:
      **kwargs: Arguments matching the fields of the parameter message.

    Returns:
      A protobuf message populated with the given key-value pairs.

    Raises:
      ValueError: If the signature has no parameter message, or if kwargs
        contains parameter assignments.
      TypeError: If kwargs contains keys that do not match fields of the
        parameter message.
    """
    if not self.parameter_message_full_name:
      raise ValueError(
          "Cannot create parameter message for a signature without parameters"
      )

    params_message = skill_utils.create_message_from_file_descriptor_set(
        self.file_descriptor_set, self.parameter_message_full_name
    )

    # We technically don't need to create blackboard_params but it allows us to
    # raise a specific error below if the user tries to pass a parameter
    # assignment.
    blackboard_params: dict[str, str] = {}
    consumed = skill_utils.set_params(params_message, blackboard_params, kwargs)

    unconsumed = set(kwargs) - set(consumed)
    if unconsumed:
      # A TypeError on unsupported kwargs is idiomatic Python.
      raise TypeError(f"Unexpected keyword arguments: {sorted(unconsumed)}")

    if blackboard_params:
      param_assignment_types = " or ".join(
          cls.__name__ for cls in typing.get_args(provided.ParamAssignment)
      )
      raise ValueError(
          f"Dynamic parameter assignments ({param_assignment_types}) cannot be"
          " used to create a fixed params message. Got parameter assignments"
          f" for paths {sorted(blackboard_params)}"
      )

    return params_message

  def create_return_value_expression(self, **kwargs) -> cel.CelExpression:
    """Creates a CEL expression for the return value message.

    Creates a CEL expression which generates an instance of the return value
    message from values on the blackboard (e.g. skill results). This is useful
    for setting 'BehaviorTree.return_value_expression' for a behavior tree with
    a return value. Example:

    ```
    sig = solution.proto_builder.create_signature(
        return_value=pb.MessageSpec(fields=[
            pb.FieldSpec(type="string", name="str_out", number=1),
            pb.FieldSpec(
                type="intrinsic_proto.Pose", name="poses_out", number=2,
                repeated=True
            ),
    ]))

    skill = solution.skills.ai.intrinsic.my_skill(...)
    tree = bt.BehaviorTree(..., root=skill)
    tree.set_asset_metadata(...)
    tree.set_signature(sig)

    tree.return_value_expression = sig.create_return_value_expression(
      str_out = my_skill.result.string_result,
      poses_out = [my_skill.result.poses[3], my_skill.result.another_pose],
    )
    ```

    Args:
      **kwargs: Mapping from field name to CEL expression (or equivalent). The
        keys must be field names of the return value message specified by the
        signature. Each value can be a CelExpression, BlackboardValue, a plain
        string representing a CEL expression or a list thereof.

    Returns:
      A CEL expression which generates an instance of the return value message
      from the given CEL expressions.

    Raises:
      ValueError: If the signature does not specify a return value message.
      TypeError: If kwargs contains keys that do not match fields of the return
        value message, or if any value is not a CelExpression (or equivalent).
    """
    if not self.return_value_message_full_name:
      raise ValueError("Signature has no return value message")

    pool = descriptors.create_descriptor_pool(self.file_descriptor_set)
    msg_descriptor = pool.FindMessageTypeByName(
        self.return_value_message_full_name
    )
    unexpected = set(kwargs) - set(msg_descriptor.fields_by_name)
    if unexpected:
      raise TypeError(
          "Unexpected keyword arguments (not matching field names in the"
          f" return value message): {sorted(unexpected)}"
      )

    # Converts 'value' to a CEL expression, recursing into lists.
    def to_expr(value: Any, key: str) -> str:
      if isinstance(
          value, (blackboard_value.BlackboardValue, cel.CelExpression, str)
      ):
        return str(value)
      elif isinstance(value, list):
        expressions = ", ".join(to_expr(item, key) for item in value)
        return f"[{expressions}]"
      else:
        raise TypeError(
            "Expected BlackboardValue, CelExpression, str, or list thereof,"
            f" got {type(value).__name__} for '{key}'"
        )

    field_exprs = ", ".join(
        f"{key}: {to_expr(value, key)}" for key, value in kwargs.items()
    )
    return cel.CelExpression(
        f"{self.return_value_message_full_name}{{{field_exprs}}}"
    )


@dataclasses.dataclass(frozen=True)
class SignatureWithArgs:
  """Represents a signature with concrete arguments or parameter assignments.

  Attributes:
    signature: The signature itself.
    params_message: The parameter message containing all concretely assigned
      values. None if the signature does not define a parameter message.
    blackboard_params: Parameter assignments to be applied dynamically during
      process execution, specified as a mapping from paths (into the parameter
      message) to CEL expressions.
  """

  signature: Signature
  params_message: protobuf_message.Message | None
  blackboard_params: dict[str, str]

  @property
  def parameter_message_full_name(self) -> str:
    """Returns signature.parameter_message_full_name."""
    return self.signature.parameter_message_full_name

  @property
  def return_value_message_full_name(self) -> str:
    """Returns signature.return_value_message_full_name."""
    return self.signature.return_value_message_full_name

  @property
  def file_descriptor_set(self) -> descriptor_pb2.FileDescriptorSet:
    """Returns signature.file_descriptor_set."""
    return self.signature.file_descriptor_set


@dataclasses.dataclass(frozen=True)
class BuilderType:
  """A message or enum type known to the proto builder service.

  Attributes:
    full_name: Full name of the type, e.g., "intrinsic_proto.Pose".
    supported: True if the type can be used in proto schemas compiled by the
      proto builder service, e.g., as the type of a FieldSpec.
    file: File which defines the type and which needs to be imported in order
      to use the type. Empty for unsupported types.
    sources: List of sources which define this type in addition to the proto
      builder service. Currently, this may only include the IDs of installed
      assets in the solution. Empty if the type is only provided by the proto
      builder service by default.
    tags: Tags classifying the type, e.g., Tag.INTRINSIC_WELL_KNOWN.
    unsupported_reason: Detailed description why the type is unsupported. None
      for supported types.
  """

  full_name: str
  supported: bool
  file: str
  sources: list[str]
  tags: list[BuilderType.Tag]
  unsupported_reason: extended_status_pb2.ExtendedStatus | None = (
      dataclasses.field(default=None, repr=False)
  )

  @utils.protoenum(
      proto_enum_type=proto_builder_pb2.BuilderType.Tag,
      unspecified_proto_enum_map_to_none=(
          proto_builder_pb2.BuilderType.TAG_UNSPECIFIED
      ),
  )
  class Tag(enum.Enum):
    """Tag classifying a builder type."""

  @classmethod
  def from_proto(cls, proto: proto_builder_pb2.BuilderType) -> BuilderType:
    known_tags = {tag.value for tag in cls.Tag}
    return cls(
        full_name=proto.full_name,
        supported=proto.HasField("supported"),
        file=proto.supported.file,
        sources=[
            id_utils.id_from_proto(source.asset_id)
            for source in proto.sources
            if source.HasField("asset_id")
        ],
        # Skip unknown tags, e.g., tags added in a newer service version.
        tags=[
            cls.Tag.from_proto(tag) for tag in proto.tags if tag in known_tags
        ],
        unsupported_reason=(
            proto.unsupported.reason if proto.HasField("unsupported") else None
        ),
    )

  def __str__(self) -> str:
    if self.supported:
      return self.full_name
    return f"{self.full_name} (unsupported)"


class BuilderTypes(list[BuilderType]):
  """A list of builder types.

  This class improves printing, e.g., it simplifies the output of
  print(solution.proto_builder.list_types(...))."""

  def __str__(self) -> str:
    # The default would use repr(t) and "[x, y, z]" style (without newlines)
    # which is very verbose.
    return "\n".join(str(t) for t in self)


def _format_builder_type_attributes(
    builder_type: BuilderType, include_file: bool
) -> list[str]:
  lines = []
  if builder_type.supported and include_file:
    lines.append(f"File: {builder_type.file}")
  tag_names = ", ".join(tag.name for tag in builder_type.tags) or "-"
  lines.append(f"Tags: {tag_names}")
  if builder_type.sources:
    lines.append("Sources:")
    lines.extend(f"  - {source}" for source in builder_type.sources)
  else:
    lines.append("Sources: -")
  return lines


def _format_field_type(field: descriptor.FieldDescriptor) -> str:
  if field.message_type is not None:
    return field.message_type.full_name
  if field.enum_type is not None:
    return field.enum_type.full_name
  # For example: "TYPE_INT64" -> "int64"
  return (
      descriptor_pb2.FieldDescriptorProto.Type.Name(field.type)
      .removeprefix("TYPE_")
      .lower()
  )


def _is_map_field(field: descriptor.FieldDescriptor) -> bool:
  return (
      field.message_type is not None
      and field.message_type.GetOptions().map_entry
  )


def _format_field(field: descriptor.FieldDescriptor) -> str:
  """Formats a field as "<name>[?]: [<label> ]<type>".

  The label can be "repeated" or "required", which mean the same in every .proto
  syntax. The "optional" label is not used because whether a field has presence
  (with or without that label) depends on the syntax of the .proto file.
  Instead, fields with presence (i.e., fields which support HasField()) are
  marked with a "?".
  """
  if _is_map_field(field):
    key = field.message_type.fields_by_name["key"]
    value = field.message_type.fields_by_name["value"]
    label = ""
    type_name = f"map<{_format_field_type(key)}, {_format_field_type(value)}>"
  else:
    if field.is_repeated:
      label = "repeated "
    elif field.is_required:
      label = "required "
    else:
      label = ""
    type_name = _format_field_type(field)

  presence_marker = "?" if field.has_presence else ""
  return f"{field.name}{presence_marker}: {label}{type_name}"


def _get_field_type_descriptor(
    field: descriptor.FieldDescriptor,
) -> descriptor.Descriptor | descriptor.EnumDescriptor | None:
  """Returns the message/enum type of a field (value type for map fields)."""
  if _is_map_field(field):
    field = field.message_type.fields_by_name["value"]
  return field.message_type or field.enum_type


def _format_child_count(
    type_descriptor: descriptor.Descriptor | descriptor.EnumDescriptor,
) -> str:
  if isinstance(type_descriptor, descriptor.Descriptor):
    count, noun = len(type_descriptor.fields), "field"
  else:
    count, noun = len(type_descriptor.values), "value"
  if count == 0:
    return f"(no {noun}s)"
  if count == 1:
    return f"(1 {noun})"
  return f"({count} {noun}s)"


def _format_comment(comment: str) -> str:
  return "\n".join(f"// {line}" for line in comment.splitlines())


def _create_type_tree_children(
    type_descriptor: descriptor.Descriptor | descriptor.EnumDescriptor,
    depth: int,  # >=1
    comments: dict[str, str],
) -> tuple[list[text_formatting.TreeNode], bool]:
  has_presence_marker = False
  if not isinstance(type_descriptor, descriptor.Descriptor):
    # children = enum values
    return [
        text_formatting.TreeNode(
            f"{value.name} = {value.number}",
            text_above=_format_comment(
                comments.get(f"{type_descriptor.full_name}.{value.name}", "")
            ),
        )
        for value in type_descriptor.values
    ], has_presence_marker

  # children = message fields
  children = []
  for field in type_descriptor.fields:
    has_presence_marker |= field.has_presence
    text = _format_field(field)
    text_above = _format_comment(comments.get(field.full_name, ""))
    field_type_descriptor = _get_field_type_descriptor(field)
    if field_type_descriptor is None:
      children.append(text_formatting.TreeNode(text, text_above))
    elif depth > 1:
      grandchildren, grandchildren_have_presence_marker = (
          _create_type_tree_children(field_type_descriptor, depth - 1, comments)
      )
      has_presence_marker |= grandchildren_have_presence_marker
      children.append(text_formatting.TreeNode(text, text_above, grandchildren))
    else:
      children.append(
          text_formatting.TreeNode(
              f"{text} {_format_child_count(field_type_descriptor)}",
              text_above,
          )
      )
  return (
      children or [text_formatting.TreeNode("(no fields)")],
      has_presence_marker,
  )


def _format_type_tree(
    full_name: str,
    file_descriptor_set: descriptor_pb2.FileDescriptorSet,
    depth: int,
    with_comments: bool,
) -> str:
  """Formats the fields or enum values of the given type as a tree."""
  pool = descriptors.create_descriptor_pool(file_descriptor_set)
  try:
    type_descriptor = pool.FindMessageTypeByName(full_name)
  except KeyError:
    type_descriptor = pool.FindEnumTypeByName(full_name)

  comments = (
      descriptors.extract_attached_comments_from_file_descriptor_set(
          file_descriptor_set
      )
      if with_comments
      else {}
  )
  children, has_presence_marker = _create_type_tree_children(
      type_descriptor, depth, comments
  )
  tree = text_formatting.TreeNode(
      full_name,
      text_above=_format_comment(comments.get(full_name, "")),
      children=children,
  ).format()
  if has_presence_marker:
    return tree + "\n\n? = field has presence (supports HasField())"
  return tree


class ProtoBuilder:
  """Wrapper for the proto builder gRPC service."""

  _stub: proto_builder_pb2_grpc.ProtoBuilderStub
  _well_known_types_loaded: bool
  _well_known_types: proto_builder_pb2.GetWellKnownTypesResponse

  _builder_types: list[BuilderType] | None
  _builder_types_supported: bool | None

  def __init__(self, stub: proto_builder_pb2_grpc.ProtoBuilderStub):
    """Constructs a new ProtoBuilder object.

    Args:
      stub: The gRPC stub to be used for communication with the service.
    """
    self._stub = stub
    self.update()

  @classmethod
  def connect(cls, grpc_channel: grpc.Channel) -> ProtoBuilder:
    """Connects to a proto builder for an existing channel.

    Args:
      grpc_channel: Channel to the gRPC service.

    Returns:
      A newly created instance of the wrapper class.

    Raises:
      grpc.RpcError: When gRPC call to service fails.
    """
    stub = proto_builder_pb2_grpc.ProtoBuilderStub(grpc_channel)
    return cls(stub)

  @error_handling.retry_on_grpc_unavailable
  def compile(
      self, proto_filename: str, proto_schema: str
  ) -> descriptor_pb2.FileDescriptorSet:
    """Compiles a proto schema into a FileDescriptorSet proto.

    Args:
      proto_filename: file name to assume for the generated FileDescriptor.
      proto_schema: The schema, e.g., the contents of a .proto file.

    Returns:
      A FileDescriptorSet for the proto_schema.

    Raises:
      grpc.RpcError: When gRPC call fails.
    """
    request = proto_builder_pb2.ProtoCompileRequest(
        proto_filename=proto_filename, proto_schema=proto_schema
    )

    response = self._stub.Compile(request)
    return response.file_descriptor_set

  @error_handling.retry_on_grpc_unavailable
  def compose(
      self,
      proto_filename: str,
      proto_package: str,
      input_descriptors: list[descriptor_pb2.DescriptorProto],
  ) -> descriptor_pb2.FileDescriptorSet:
    """Composes a list of DescriptorProtos into a FileDescriptorSet proto.

    The fields in the input descriptors must point to either native proto types
    or a message contained in the well known types. Use get_well_known_types()
    for a list of the available message types.

    Args:
      proto_filename: file name to assume for the generated FileDescriptor.
      proto_package: the proto package the input_descriptors are in.
      input_descriptors: list of DescriptorProto describing the messages.

    Returns:
      A FileDescriptorSet for the input_descriptors.

    Raises:
      grpc.RpcError: When gRPC call fails.
    """
    request = proto_builder_pb2.ProtoComposeRequest(
        proto_filename=proto_filename,
        proto_package=proto_package,
        input_descriptor=input_descriptors,
    )

    response = self._stub.Compose(request)
    return response.file_descriptor_set

  @error_handling.retry_on_grpc_unavailable
  def _load_well_known_types(self):
    if self._well_known_types_loaded:
      return

    response = self._stub.GetWellKnownTypes(
        proto_builder_pb2.GetWellKnownTypesRequest()
    )
    self._well_known_types = response
    self._well_known_types_loaded = True

  def get_well_known_types(self) -> list[str]:
    """Retrieves a list of well known types.

    Returns:
      A list of full names for the well known types.

    Raises:
      grpc.RpcError: When gRPC call fails.
    """
    self._load_well_known_types()
    return list(self._well_known_types.type_names)

  def update(self) -> None:
    """Clears all locally cached types.

    The types are fetched again from the proto builder service when they are
    needed next. Call this, e.g., after installing, updating or removing assets
    in the solution.
    """
    self._well_known_types_loaded = False
    self._well_known_types = proto_builder_pb2.GetWellKnownTypesResponse()
    self._builder_types = None
    self._builder_types_supported = None

  @error_handling.retry_on_grpc_unavailable
  def _get_builder_types(self) -> list[BuilderType]:
    if self._builder_types is None:
      builder_types = []
      request = proto_builder_pb2.ListBuilderTypesRequest(
          view=proto_builder_pb2.BUILDER_TYPE_VIEW_DETAIL
      )
      while True:
        response = self._stub.ListBuilderTypes(request)
        builder_types.extend(BuilderType.from_proto(t) for t in response.types)
        if not response.next_page_token:
          break
        request.page_token = response.next_page_token
      self._builder_types = builder_types
    return self._builder_types


  # TODO(b/597633086): Remove once ListBuilderTypes can be assumed to always be
  # available.

  def _are_builder_types_supported(self) -> bool:

    """Returns whether the service supports ListBuilderTypes/GetBuilderType.

    Older services don't implement these RPCs. Calling them directly, however,
    can't tell whether they exist, because the ingress can return UNIMPLEMENTED
    if the service is temporarily unavailable. Instead, this relies on a side
    effect of the change which added these RPCs: Compile() switched from a fixed
    well-known types pool to a merged descriptor pool. Line and column numbers
    have no meaning in merged files, so all the returned source code locations
    now have the span [0, 0, 0] (previously, the values were !=0).
    """

    if self._builder_types_supported is None:
      # Compile an artificial file forcing empty.proto to be in the response.
      file_descriptor_set = self.compile(
          "check.proto", 'import "google/protobuf/empty.proto";'
      )
      (empty_file,) = [
          f
          for f in file_descriptor_set.file
          if f.name == "google/protobuf/empty.proto"
      ]
      self._builder_types_supported = all(
          all(value == 0 for value in location.span)
          for location in empty_file.source_code_info.location
      )
    return self._builder_types_supported


  # TODO(b/597633086): Remove once ListBuilderTypes can be assumed to always be
  # available.

  def _get_well_known_types_as_builder_types(self) -> list[BuilderType]:
    self._load_well_known_types()
    return [
        BuilderType(
            full_name=version.message_full_name,
            supported=True,
            file=version.file,
            sources=[],
            tags=[],
        )
        for type_with_versions in self._well_known_types.types_with_versions
        for version in type_with_versions.versions
    ]

  def list_types(
      self,
      full_name_regex: str | None = None,
      *,
      supported: bool | None = None,
      tags: Iterable[BuilderType.Tag | str] = (),
      source_regexes: Iterable[str] = (),
      file_regex: str | None = None,
  ) -> BuilderTypes:
    """Lists the message and enum types known to the proto builder service.

    The parameters represent various filter options. Only types matching all of
    the given filters are listed. If no filters are given, all types are listed.

    If you want to run more complex queries you can also filter the types
    yourself. For example:
      - [t for t in solution.proto_builder.list_types()
            if ("ai.intrinsic.my_skill" in t.sources and (
                    BuilderType.Tag.SKILL_RETURN in t.tags or
                    "Config" in t.full_name))]
      - [t for t in solution.proto_builder.list_types(supported=True)
                  if len(t.sources)==2]

    Args:
      full_name_regex: If set, only lists types whose full name matches this
        regular expression (see re.search()). A plain substring works as well.
      supported: If set, only lists types which are supported (True) or
        unsupported (False).
      tags: Tags of which a type must have at least one. Each tag can be given
        as a BuilderType.Tag value or as its name, e.g., "SKILL_PARAM".
      source_regexes: Regular expressions (see re.search()) of which at least
        one must match one of the sources of a type, e.g.,
        ["ai.intrinsic.move_robot"].
      file_regex: If set, only lists supported types whose file matches this
        regular expression (see re.search()), e.g., "^intrinsic/math/proto/". A
        plain path works as well but also matches longer paths containing it.

    Returns:
      The list of matching types.
    """
    if file_regex is not None and supported is False:
      raise ValueError(
          "'file_regex' cannot be combined with supported=False (unsupported"
          " types have no file)"
      )
    if not isinstance(tags, Iterable) or isinstance(tags, str):
      raise TypeError(
          f"'tags' must be an iterable of tags, got {type(tags).__name__}. "
          "Use, e.g., tags=['SKILL_PARAM'] for a single tag."
      )
    if not isinstance(source_regexes, Iterable) or isinstance(
        source_regexes, str
    ):
      raise TypeError(
          "'source_regexes' must be an iterable of strings, got"
          f" {type(source_regexes).__name__}. Use, e.g.,"
          " source_regexes=['my_skill'] for a single regular expression."
      )

    full_name_re = (
        re.compile(full_name_regex) if full_name_regex is not None else None
    )
    file_re = re.compile(file_regex) if file_regex is not None else None
    accepted_tags = set()
    for t in tags:
      if isinstance(t, BuilderType.Tag):
        accepted_tags.add(t)
      elif isinstance(t, str):
        accepted_tags.add(BuilderType.Tag.from_name(t))
      else:
        raise TypeError(
            "'tags' must contain strings or BuilderType.Tag values, got"
            f" {type(t).__name__}."
        )
    source_res = [re.compile(r) for r in source_regexes]

    def matches(t: BuilderType) -> bool:
      return (
          (full_name_re is None or full_name_re.search(t.full_name) is not None)
          and (supported is None or t.supported == supported)
          and (not accepted_tags or any(tag in accepted_tags for tag in t.tags))
          and (
              not source_res
              or any(r.search(s) for r in source_res for s in t.sources)
          )
          and (
              file_re is None
              # Unsupported types have an empty file which could still match.
              or (t.supported and file_re.search(t.file) is not None)
          )
      )

    return BuilderTypes(t for t in self._get_builder_types() if matches(t))

  def _find_builder_type(self, full_name: str) -> BuilderType:
    for builder_type in self._get_builder_types():
      if builder_type.full_name == full_name:
        return builder_type
    raise ValueError(
        f"Unknown type '{full_name}'. Use list_types() to find known types."
    )

  @error_handling.retry_on_grpc_unavailable
  def _get_full_builder_type(
      self, full_name: str
  ) -> proto_builder_pb2.BuilderType:
    return self._stub.GetBuilderType(
        proto_builder_pb2.GetBuilderTypeRequest(
            full_name=full_name,
            view=proto_builder_pb2.BUILDER_TYPE_VIEW_FULL,
        )
    )

  def format_type_description(
      self,
      builder_type: str | BuilderType,
      *,
      depth: int = 1,
      mode: Literal["tree", "vtree", "proto"] = "tree",
  ) -> str:
    """Returns the description of a type which describe_type() prints.

    See describe_type() for details.

    Args:
      builder_type: The full name of the type or a type returned by
        list_types().
      depth: The number of levels of the tree.
      mode: The kind of description of supported types, "tree", "vtree" or
        "proto".

    Returns:
      A human-readable, multi-line description of the type.
    """
    if mode not in ("tree", "vtree", "proto"):
      raise ValueError(
          f"'mode' must be 'tree', 'vtree' or 'proto', got '{mode}'"
      )
    if depth < 1:
      raise ValueError(f"'depth' must be at least 1, got {depth}")
    if isinstance(builder_type, str):
      builder_type = self._find_builder_type(builder_type)

    if builder_type.supported:
      full_builder_type = self._get_full_builder_type(builder_type.full_name)
      if mode == "proto":
        lines = [full_builder_type.supported.proto_source.rstrip("\n")]
      else:
        lines = [
            _format_type_tree(
                builder_type.full_name,
                full_builder_type.supported.file_descriptor_set,
                depth,
                with_comments=mode == "vtree",
            )
        ]
    else:
      lines = [str(builder_type)]
      reason = (
          str(
              status_exception.ExtendedStatusError.create_from_proto(
                  builder_type.unsupported_reason
              )
          ).rstrip("\n")
          if builder_type.unsupported_reason is not None
          else "<no reason found>"
      )
      lines.extend([
          "",
          "This type is unsupported because of the following reason:",
          reason,
      ])
    lines.append("")
    # In "proto" mode, the file is already printed as part of the proto source.
    lines.extend(
        _format_builder_type_attributes(
            builder_type, include_file=mode != "proto"
        )
    )
    return "\n".join(lines)

  def describe_type(
      self,
      builder_type: str | BuilderType,
      *,
      depth: int = 1,
      mode: Literal["tree", "vtree", "proto"] = "tree",
  ) -> None:
    """Prints a description of a message or enum type.

    For supported types, the description shows the fields of a message type
    (or the values of an enum type) as a tree or the definition of the type in
    .proto syntax, depending on 'mode'. For unsupported types, the description
    includes the reason why the type is unsupported.

    Args:
      builder_type: The full name of the type or a type returned by
        list_types().
      depth: The number of levels of the tree. With depth=1, only the fields of
        the type itself are shown. With larger values, fields of message and
        enum types are expanded recursively. Ignored in "proto" mode.
      mode: The kind of description printed for supported types:
        - "tree": The fields of a message type (or the values of an enum type)
          as a tree.
        - "vtree": Verbose tree. Like "tree" but also shows the comments of the
          type and of its fields (or enum values).
        - "proto": The definition of the type in .proto syntax, including
          comments. It is generated from descriptors, so the formatting differs
          from the original source.
    """
    print(self.format_type_description(builder_type, depth=depth, mode=mode))

  def create_message(
      self,
      package: str,
      name: str,
      fields: dict[
          str,
          type[int] | type[float] | type[str] | type[bool] | type[bytes] | str,
      ],
  ) -> protobuf_message.Message:
    """Creates a new custom message.

    Example usage:
      create_message('my_pkg', 'MyMessage', {
          'x': float,
          'a': str,
          'object' : 'intrinsic_proto.world.ObjectReference'})

    Args:
      package: The proto package for the message.
      name: The name of the message.
      fields: dict from field name to field type. The type can either be a
        python type, i.e., `int`, `float`, `str`, `bool`, `bytes` or the name of
        a well known type (see get_well_known_types).

    Returns:
      An instance of the new message.
    """
    # 1. Check that all fields refer to built-in types or well known types
    well_known_types = self.get_well_known_types()
    for field_name, field_type in fields.items():
      if isinstance(field_type, str):
        if field_type not in well_known_types:
          raise solutions_errors.InvalidArgumentError(
              f"Field {field_name} with type {field_type} is not a well known"
              " type."
          )
    # 2. Compose a file descriptor set
    proto_filename = package + "_" + name
    proto_filename = proto_filename.replace(".", "_")
    proto_filename = proto_filename + ".proto"
    msg_descriptor = descriptor_pb2.DescriptorProto(name=name)
    for field_number, field in enumerate(fields.items()):
      field_name, field_type = field
      if isinstance(field_type, str):
        msg_descriptor.field.append(
            descriptor_pb2.FieldDescriptorProto(
                name=field_name,
                number=field_number + 1,
                type_name=field_type,
                type=descriptor_pb2.FieldDescriptorProto.TYPE_MESSAGE,
                label=descriptor_pb2.FieldDescriptorProto.LABEL_OPTIONAL,
            )
        )
      elif isinstance(field_type, type):
        # There are multiple proto types mapping to the same python type. Thus
        # when inverting the mapping here we must pick a type, e.g., a python
        # int is TYPE_INT64.
        if field_type == int:
          proto_field_type = descriptor_pb2.FieldDescriptorProto.TYPE_INT64
        elif field_type == float:
          proto_field_type = descriptor_pb2.FieldDescriptorProto.TYPE_DOUBLE
        elif field_type == str:
          proto_field_type = descriptor_pb2.FieldDescriptorProto.TYPE_STRING
        elif field_type == bool:
          proto_field_type = descriptor_pb2.FieldDescriptorProto.TYPE_BOOL
        elif field_type == bytes:
          proto_field_type = descriptor_pb2.FieldDescriptorProto.TYPE_BYTES
        else:
          raise solutions_errors.InvalidArgumentError(
              f"Field {field_name} does not have a supported type:"
              f" {field_type}."
          )
        msg_descriptor.field.append(
            descriptor_pb2.FieldDescriptorProto(
                name=field_name,
                number=field_number + 1,
                type=proto_field_type,
                label=descriptor_pb2.FieldDescriptorProto.LABEL_OPTIONAL,
            )
        )
      else:
        raise solutions_errors.InvalidArgumentError(
            f"For field {field_name}, type {field_type} is not supported"
        )
    file_descriptor_set = self.compose(
        proto_filename, package, [msg_descriptor]
    )

    # 3. Construct the message out of the file descriptor set
    return skill_utils.create_message_from_file_descriptor_set(
        file_descriptor_set, package + "." + name
    )

  def _generate_import_lines(
      self,
      *specs: MessageSpec | None,
  ) -> list[str]:
    used_types: set[str] = set()
    imports_to_add: set[str] = set()
    for spec in specs:
      if spec is not None:
        for field in spec.fields:
          if isinstance(field, FieldSpec):
            if field.has_field_metadata:
              imports_to_add.add(_FIELD_METADATA_FILE)
            used_types.add(str(field.type))
          elif isinstance(field, MapFieldSpec):
            used_types.add(str(field.value_type))
          elif isinstance(field, DependencySpec):
            imports_to_add.add(_RESOLVED_DEPENDENCY_FILE)
            imports_to_add.add(_FIELD_METADATA_FILE)

    if used_types:

      # TODO(b/597633086): Remove fallback once ListBuilderTypes can be assumed
      # to always be available.

      if self._are_builder_types_supported():
        builder_types = self._get_builder_types()
      else:
        # Older proto builder services only support the well-known types.
        builder_types = self._get_well_known_types_as_builder_types()
      type_files = {t.full_name: t.file for t in builder_types if t.supported}
      unsupported_types = {
          t.full_name for t in builder_types if not t.supported
      }

      for used_type in used_types:
        if used_type in unsupported_types:
          raise ValueError(
              f"Type '{used_type}' is defined in the solution but cannot be"
              " supported by the proto builder service. Use"
              f" solution.proto_builder.describe_type('{used_type}') to see"
              " why."
          )
        if used_type in type_files:
          imports_to_add.add(type_files[used_type])

    return [f'import "{imp}";' for imp in sorted(imports_to_add)]

  def _message_spec_to_proto_lines(
      self, name: str, spec: MessageSpec
  ) -> list[str]:
    lines = [f"message {name} {{"]
    for field in spec.fields:
      if field.description is not None and field.description.strip():
        for desc_line in field.description.strip().splitlines():
          lines.append(f"  // {desc_line}")

      field_line = "  "
      if isinstance(field, FieldSpec):
        if field.repeated:
          field_line += "repeated "
        elif field.optional:
          field_line += "optional "
        field_line += f"{field.type} {field.name} = {field.number}"
        if field.has_field_metadata:
          field_line += f" [({_FIELD_METADATA_OPTION}) = {{"
          if field.unit:
            field_line += f'unit: "{field.unit}"'
          if field.is_icon2_position_part:
            field_line += " is_icon2_position_part: true"
          if field.is_installed_scene_object_asset:
            field_line += " is_installed_scene_object_asset: true"
          field_line += "}]"
        field_line += ";"
      elif isinstance(field, MapFieldSpec):
        field_line += (
            f"map<{field.key_type}, {field.value_type}> {field.name} ="
            f" {field.number};"
        )
      elif isinstance(field, DependencySpec):
        if field.repeated:
          field_line += "repeated "
        elif field.optional:
          field_line += "optional "
        field_line += (
            f"{_RESOLVED_DEPENDENCY_TYPE} {field.name} = {field.number}"
            f" [({_FIELD_METADATA_OPTION}).dependency = {{"
        )
        for requirement in field.requires:
          field_line += f' requires: "{requirement}"'
        if field.requires_object:
          field_line += " requires_object: {}"
        field_line += "}];"

      lines.append(field_line)
    lines.append("}")
    return lines

  def _proto_schema_for_signature(
      self,
      package_name: str,
      parameters: MessageSpec | None = None,
      return_value: MessageSpec | None = None,
  ) -> str:
    proto_lines = [
        'syntax = "proto3";',
        f"package {package_name};",
        "",
    ]

    proto_lines.extend(self._generate_import_lines(parameters, return_value))
    proto_lines.append("")

    if parameters is not None:
      proto_lines.extend(
          self._message_spec_to_proto_lines(_DEFAULT_PARAM_MSG_NAME, parameters)
      )
      proto_lines.append("")

    if return_value is not None:
      proto_lines.extend(
          self._message_spec_to_proto_lines(
              _DEFAULT_RETURN_MSG_NAME, return_value
          )
      )
      proto_lines.append("")

    return "\n".join(proto_lines)

  def create_signature(
      self,
      *,
      parameters: MessageSpec | None = None,
      return_value: MessageSpec | None = None,
  ) -> Signature:
    """Creates a Signature from parameters and return value specs.

    The FileDescriptorSet of the returned Signature consists of a file
    descriptor containing definitions for the messages specified by 'parameters'
    and 'return_value'. If the given MessageSpecs use message or enum types
    known to the proto builder (see list_types()), the corresponding file
    descriptors are included automatically.

    If a given MessageSpec is None, no message definition is generated for it.
    If both MessageSpecs are None, a Signature with an empty file descriptor set
    is returned.

    Args:
      parameters: Specification of the parameters message. If None, no parameter
        message is created.
      return_value: Specification of the return value message. If None, no
        return value message is created.

    Returns:
      A Signature object containing the compiled descriptors and message names.

    Raises:
      ValueError: If any field specs contained in the given message specs have
        'arg' set, or if any field specs use types which are classified as
        unsupported (see list_types()).
    """

    # Check that the passed specs do not define any args
    if parameters is not None:
      for field in parameters.fields:
        if (
            isinstance(field, (FieldSpec, MapFieldSpec))
            and field.arg is not None
        ):
          raise ValueError(
              f"Parameter field '{field.name}' has arg set. Use"
              " create_signature_with_args() to directly create a"
              " SignatureWithArgs."
          )
    if return_value is not None:
      for field in return_value.fields:
        if (
            isinstance(field, (FieldSpec, MapFieldSpec))
            and field.arg is not None
        ):
          raise ValueError(f"Return value field '{field.name}' has arg set")

    if parameters is None and return_value is None:
      return Signature()

    # Generate a unique file and package name.
    proto_filename, package_name = _generate_proto_filename_and_package()
    proto_schema = self._proto_schema_for_signature(
        package_name, parameters, return_value
    )

    file_descriptor_set = self.compile(proto_filename, proto_schema)

    param_full_name = (
        f"{package_name}.{_DEFAULT_PARAM_MSG_NAME}"
        if parameters is not None
        else ""
    )
    return_full_name = (
        f"{package_name}.{_DEFAULT_RETURN_MSG_NAME}"
        if return_value is not None
        else ""
    )

    return Signature(
        parameter_message_full_name=param_full_name,
        return_value_message_full_name=return_full_name,
        file_descriptor_set=file_descriptor_set,
    )

  def create_signature_with_args(
      self,
      *,
      parameters: MessageSpec | None = None,
      return_value: MessageSpec | None = None,
  ) -> SignatureWithArgs:
    """Creates a SignatureWithArgs from parameters and return value specs.

    This is a convenience method for creating a SignatureWithArgs in one step
    instead of using create_signature() followed by Signature.with_args(). The
    desired args can directly be specified in the passed message specs using
    FieldSpec.arg / MapFieldSpec.arg.

    Args:
      parameters: Specification of the parameters message which includes the
        args to be passed. If None, no parameter message is created.
      return_value: Specification of the return value message. Cannot include
        any args (return values cannot have args). If None, no return value
        message is created.

    Returns:
      A SignatureWithArgs object containing the compiled Signature together with
      corresponding parameter assignments.

    Raises:
      ValueError: If any field specs contained in the 'return_value' message
        spec have 'arg' set, or if any field specs use types which are
        classified as unsupported (see list_types()).
    """
    # Create a copy of 'parameters' without args, create_signature() does not
    # accept any field specs with args.
    argless_parameters = None
    kwargs = {}
    if parameters is not None:
      argless_fields = []
      for field in parameters.fields:
        if field.arg is not None:
          kwargs[field.name] = field.arg
        argless_fields.append(dataclasses.replace(field, arg=None))
      argless_parameters = dataclasses.replace(
          parameters, fields=argless_fields
      )

    signature = self.create_signature(
        parameters=argless_parameters,
        return_value=return_value,
    )

    return signature.with_args(**kwargs)
