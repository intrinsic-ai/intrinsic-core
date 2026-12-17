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

"""Typed references to values on the blackboard."""

from __future__ import annotations

from collections.abc import Mapping
from typing import Any
from typing import cast
from typing import Type

from google.protobuf import descriptor
from google.protobuf import message


def _get_sub_fields(
    message_type_or_field: Type[message.Message] | descriptor.FieldDescriptor,
) -> Mapping[str, descriptor.FieldDescriptor]:
  if isinstance(message_type_or_field, descriptor.FieldDescriptor):
    if message_type_or_field.message_type is None:
      return {}
    return message_type_or_field.message_type.fields_by_name

  return cast(
      descriptor.Descriptor, message_type_or_field.DESCRIPTOR
  ).fields_by_name


class BlackboardValue:
  """Reference to a value on the blackboard.

  Can refer to a whole value on the blackboard or to a part of it (a field, or
  an element of a repeated field). Sub-fields can be accessed as attributes,
  which enables auto-completion. Can be used to parameterize skills and other
  nodes with (parts of) blackboard values via CEL expressions.

  Attributes:
    is_toplevel_value: True, if this value refers to a whole value on the
      blackboard, i.e., it has no parent.
    is_repeated: True, if the value refers to a repeated field.
    value_type: The message type of the value. Only valid for top-level
      values.
    field_descriptor: Descriptor of the field this value refers to (of the
      repeated field for elements of repeated fields). Only valid for values
      which are not top-level.
  """

  _message_type_or_field: Type[message.Message] | descriptor.FieldDescriptor
  _parent: BlackboardValue | None
  _name: str
  _scope: str | None
  _repeated: bool
  _root_value_access_path: str | None = None

  def __init__(
      self,
      *,
      name: str,
      message_type_or_field: Type[message.Message] | descriptor.FieldDescriptor,
      parent: BlackboardValue | None,
      repeated: bool = False,
      scope: str | None = None,
  ):
    """Creates a new BlackboardValue object.

    Intended for internal use. Use create_toplevel_value() below to create
    top-level values.

    Args:
      name: The blackboard key for top-level values. Otherwise, the part of the
        CEL expression which is appended to the parent's expression, e.g., the
        field name or "[0]" for an element of a repeated field.
      message_type_or_field: Message type for top-level values, otherwise the
        descriptor of the field this value refers to.
      parent: None for top-level values, otherwise the value containing the
        field or element this value refers to.
      repeated: True if this value refers to a whole repeated field (False for
        its elements).
      scope: The scope for lookups, if the BlackboardValue has an explicit scope
        set.
    """
    is_field = isinstance(message_type_or_field, descriptor.FieldDescriptor)
    if parent is None and is_field:
      raise ValueError(
          "Top-level blackboard values (without parent) require a message"
          " type, got a field descriptor."
      )
    if parent is not None and not is_field:
      raise ValueError(
          "Blackboard values with a parent require a field descriptor, got a"
          " message type."
      )
    self._message_type_or_field = message_type_or_field
    self._parent = parent
    self._name = name
    self._repeated = repeated
    self._scope = scope

    # register all message fields as attributes to facilitate auto-completion
    for field_name in _get_sub_fields(message_type_or_field):
      setattr(self, field_name, None)

  @classmethod
  def create_toplevel_value(
      cls,
      message_type: Type[message.Message],
      key: str,
      scope: str | None = None,
  ) -> BlackboardValue:
    """Creates a top-level blackboard value.

    Args:
      message_type: Message type of the value.
      key: Key of the value on the blackboard.
      scope: The scope for lookups, if the value has an explicit scope.

    Returns:
      The new blackboard value.
    """
    return cls(
        name=key,
        message_type_or_field=message_type,
        parent=None,
        scope=scope,
    )

  def __getattribute__(self, name: str) -> Any:
    """Returns the named attribute of BlackboardValue.

    If the requested name is part of the attributes which got registered in
    __init__, extract the relevant type information, create the corresponding
    BlackboardValue and return it. Fallback to default behavior otherwise.

    This way we can handle protos which contain themselves as only the
    currently accessed value gets computed.

    We are overriding __getattribute__ instead of __getattr__ as it is invoked
    before checking the actual attributes. Since we have added the attributes,
    which should become BlackboardValues once accessed, and given
    them a None value, __getattr__ would simply return this as it is only
    called as a fallback, in case an attribute is not found. However, we need
    to add the attributes before constructing them to facilitate
    auto-completion.

    Args:
      name: the name of attribute to return.

    Returns:
      The requested attribute, computing it in case it is supposed to be a
      BlackboardValue.
    """
    # Uses object.__getattribute__() to avoid infinite recursion.
    sub_fields = _get_sub_fields(
        object.__getattribute__(self, "_message_type_or_field")
    )
    if name not in sub_fields:
      return super().__getattribute__(name)

    field = sub_fields[name]
    # TODO(b/225170958) This is a workaround for Duration/Timestamp being
    # treated differently by CEL and can be removed once the bug gets resolved.
    if field.containing_type and field.containing_type.full_name in [
        "google.protobuf.Duration",
        "google.protobuf.Timestamp",
    ]:
      if name == "seconds":
        name = "getSeconds()"
      elif name == "nanos":
        name = "getMilliseconds() * 1000000"
    return BlackboardValue(
        name=name,
        message_type_or_field=field,
        parent=self,
        repeated=field.is_repeated,
    )

  def __getitem__(self, key: int | str | BlackboardValue) -> BlackboardValue:
    """Returns a reference to an element of a repeated field.

    Args:
      key: The index of the element. Can be an int, a BlackboardValue (whose
        CEL expression is used) or a str, which is inserted verbatim as a CEL
        expression (e.g., '"my_key"' for a string key of a map).

    Returns:
      A reference to the element.

    Raises:
      ValueError: If this value does not refer to a repeated field.
    """
    if not isinstance(key, (int, BlackboardValue, str)):
      raise TypeError(
          "Expected an int value, string value or BlackboardValue for the key."
      )
    if isinstance(key, BlackboardValue):
      key = key.value_access_path()
    if self._repeated:
      return BlackboardValue(
          name=f"[{key}]",
          message_type_or_field=self._message_type_or_field,
          parent=self,
          repeated=False,
      )
    raise ValueError("Not a repeated field.")

  def __str__(self) -> str:
    """Returns the CEL expression of this value (see value_access_path())."""
    return self.value_access_path()

  def __add__(self, other: str) -> str:
    return self.value_access_path() + str(other)

  def __radd__(self, other: str) -> str:
    return str(other) + self.value_access_path()

  def set_root_value_access_path(self, cel_path: str):
    """Sets the CEL expression which refers to this value.

    This is usually used to create a BlackboardValue with the type information
    of a sub-field of another known value, where this sub-field is available on
    the blackboard under another name.

    Args:
      cel_path: The path to use for this blackboard value.
    """
    self._root_value_access_path = cel_path

  def value_access_path(self) -> str:
    """Returns the CEL expression which refers to this value.

    The returned string is used when accessing the value on the blackboard,
    which may not yet exist. This way we can also use parts of a message for
    parameterizing another skill or computing additional values.

    Returns:
      Its name if no parent is present, otherwise concatenates the name to the
      value_access_path of the parent. If root_value_access_path is set, returns
      that value instead. This will be used to access values within messages on
      the blackboard.
    """
    if self._root_value_access_path is not None:
      return self._root_value_access_path
    elif self._parent is None:
      return self._name
    else:
      if self._parent.is_repeated:
        return self._parent.value_access_path() + self._name
      return self._parent.value_access_path() + "." + self._name

  def scope(self) -> str | None:
    return self._scope

  @property
  def is_toplevel_value(self) -> bool:
    return self._parent is None

  @property
  def is_repeated(self) -> bool:
    return self._repeated

  @property
  def value_type(self) -> Type[message.Message]:
    if isinstance(self._message_type_or_field, descriptor.FieldDescriptor):
      raise ValueError(
          "Not a top-level blackboard value, type information not available."
      )
    return self._message_type_or_field

  @property
  def field_descriptor(self) -> descriptor.FieldDescriptor:
    if not isinstance(self._message_type_or_field, descriptor.FieldDescriptor):
      raise ValueError(
          "Top-level blackboard value, field descriptor not available."
      )
    return self._message_type_or_field
