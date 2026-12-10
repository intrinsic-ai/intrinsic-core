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

from absl.testing import absltest
from absl.testing import parameterized

from intrinsic.manipulation.skills.force import contact_stiffness_params
from intrinsic.manipulation.skills.force import contact_stiffness_pb2


class ContactStiffnessTest(parameterized.TestCase):

  @parameterized.named_parameters(
      dict(
          testcase_name="low",
          preset=contact_stiffness_params.Preset.LOW,
          expected_value=5000,
      ),
      dict(
          testcase_name="medium",
          preset=contact_stiffness_params.Preset.MEDIUM,
          expected_value=60000,
      ),
      dict(
          testcase_name="high",
          preset=contact_stiffness_params.Preset.HIGH,
          expected_value=100000,
      ),
  )
  def test_values_return_expected_value(
      self, preset: contact_stiffness_params.Preset, expected_value: float
  ):
    self.assertEqual(preset.value, expected_value)

  @parameterized.named_parameters(
      dict(
          testcase_name="low",
          proto=contact_stiffness_pb2.CONTACT_STIFFNESS_LOW,
          expected=contact_stiffness_params.Preset.LOW,
      ),
      dict(
          testcase_name="medium",
          proto=contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM,
          expected=contact_stiffness_params.Preset.MEDIUM,
      ),
      dict(
          testcase_name="high",
          proto=contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH,
          expected=contact_stiffness_params.Preset.HIGH,
      ),
  )
  def test_from_proto_returns_valid_enum(
      self,
      proto: contact_stiffness_pb2.ContactStiffnessValues,
      expected: contact_stiffness_params.Preset,
  ):
    self.assertEqual(
        contact_stiffness_params.Preset.from_proto(proto), expected
    )

  def test_from_unspecified_proto_raises_error(self):
    with self.assertRaisesRegex(
        ValueError, "contact_stiffness is not defined."
    ):
      contact_stiffness_params.Preset.from_proto(
          contact_stiffness_pb2.CONTACT_STIFFNESS_UNSPECIFIED
      )

  @parameterized.named_parameters(
      dict(
          testcase_name="low",
          params=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_LOW
          ),
          expected=contact_stiffness_params.Preset.LOW.value,
      ),
      dict(
          testcase_name="medium",
          params=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_MEDIUM
          ),
          expected=contact_stiffness_params.Preset.MEDIUM.value,
      ),
      dict(
          testcase_name="high",
          params=contact_stiffness_pb2.ContactStiffnessParams(
              default_contact_stiffness=contact_stiffness_pb2.CONTACT_STIFFNESS_HIGH
          ),
          expected=contact_stiffness_params.Preset.HIGH.value,
      ),
      dict(
          testcase_name="custom_value",
          params=contact_stiffness_pb2.ContactStiffnessParams(
              mechanical_stiffness_at_contact=15000,
          ),
          expected=15000,
      ),
  )
  def test_from_params_returns_correct_stiffness(
      self,
      params: contact_stiffness_pb2.ContactStiffnessParams,
      expected: float,
  ):
    self.assertEqual(contact_stiffness_params.from_params(params), expected)

  @parameterized.named_parameters(
      dict(
          testcase_name="empty_params",
          params=contact_stiffness_pb2.ContactStiffnessParams(),
          expected_error="contact_stiffness is not defined.",
      ),
      dict(
          testcase_name="negative",
          params=contact_stiffness_pb2.ContactStiffnessParams(
              mechanical_stiffness_at_contact=-1
          ),
          expected_error=(
              "mechanical_stiffness_at_contact is -1.0 N/m but must be between"
              " 0.0 and inf N/m."
          ),
      ),
  )
  def test_from_invalid_params_raises_error(
      self,
      params: contact_stiffness_pb2.ContactStiffnessParams,
      expected_error: str,
  ):
    with self.assertRaisesRegex(ValueError, expected_error):
      contact_stiffness_params.from_params(params)

  @parameterized.named_parameters(
      dict(
          testcase_name="stiffness_too_low",
          stiffness=10.0,
          expected_error=(
              "mechanical_stiffness_at_contact is 10.0 N/m but must be between"
              " 100.0 and 1000.0 N/m."
          ),
      ),
      dict(
          testcase_name="stiffness_too_high",
          stiffness=2000.0,
          expected_error=(
              "mechanical_stiffness_at_contact is 2000.0 N/m but must be"
              " between 100.0 and 1000.0 N/m."
          ),
      ),
  )
  def test_from_params_out_of_range_raises_error(
      self,
      stiffness: float,
      expected_error: str,
  ):
    with self.assertRaisesRegex(ValueError, expected_error):
      contact_stiffness_params.from_params(
          contact_stiffness_pb2.ContactStiffnessParams(
              mechanical_stiffness_at_contact=stiffness
          ),
          min_stiffness=100.0,
          max_stiffness=1000.0,
      )


if __name__ == "__main__":
  absltest.main()
