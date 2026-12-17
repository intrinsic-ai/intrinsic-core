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
import hypothesis
from hypothesis import strategies
import numpy as np

from intrinsic.icon.equipment import force_control_settings_pb2
from intrinsic.icon.proto import cart_space_pb2
from intrinsic.manipulation.skills.force import utils
from intrinsic.math.python import data_types
from intrinsic.solutions.testing import compare


def fuzz_settings() -> hypothesis.settings:
  return hypothesis.settings(
      verbosity=hypothesis.Verbosity.verbose,
  )


VALID_FORCE_CONTROL_SETTINGS = force_control_settings_pb2.ForceControlSettings(
    excessive_force_threshold=37.0,
    excessive_torque_threshold=15.0,
    virtual_translational_inertia=17.0,
    virtual_rotational_inertia=18.0,
    sensed_wrench_deadband=cart_space_pb2.Wrench(
        x=1.2, y=2.3, z=3.4, rx=4.5, ry=5.6, rz=6.7
    ),
)


class UtilsTest(parameterized.TestCase):

  def test_directional_stiffness_is_correct(self):
    np.testing.assert_allclose(
        utils.compute_directional_stiffness(
            np.array([0, 0, 1]),
            20,
            30,
        ),
        np.block([
            [np.array([[20, 0, 0], [0, 20, 0], [0, 0, 0]]), np.zeros((3, 3))],
            [np.zeros((3, 3)), np.array([[30, 0, 0], [0, 30, 0], [0, 0, 30]])],
        ]),
    )

  def test_overdamping_is_correct(self):
    np.testing.assert_allclose(
        utils.compute_overdamping(np.eye(6), 10),
        np.eye(6) * 70.54076835,
    )

  def test_box_cartesian_limits_are_correct(self):
    limits = utils.create_cartesian_limits(
        max_translational_velocity=0.5,
        max_translational_acceleration=0.6,
        max_translational_jerk=0.7,
        max_rotational_velocity=0.8,
        max_rotational_acceleration=0.9,
        max_rotational_jerk=0.11,
    )

    self.assertEqual(limits.min_translational_velocity, [-0.5] * 3)
    self.assertEqual(limits.max_translational_velocity, [0.5] * 3)
    self.assertEqual(limits.min_translational_acceleration, [-0.6] * 3)
    self.assertEqual(limits.max_translational_acceleration, [0.6] * 3)
    self.assertEqual(limits.min_translational_jerk, [-0.7] * 3)
    self.assertEqual(limits.max_translational_jerk, [0.7] * 3)
    self.assertEqual(limits.max_rotational_velocity, 0.8)
    self.assertEqual(limits.max_rotational_acceleration, 0.9)
    self.assertEqual(limits.max_rotational_jerk, 0.11)

  def test_force_control_params_from_proto_returns_params(self):
    got_params = utils.ForceControlParams.from_proto(
        VALID_FORCE_CONTROL_SETTINGS
    )

    np.testing.assert_array_equal(
        got_params.sensed_wrench_deadband.force, [1.2, 2.3, 3.4]
    )
    np.testing.assert_array_equal(
        got_params.sensed_wrench_deadband.torque, [4.5, 5.6, 6.7]
    )
    self.assertEqual(
        got_params.excessive_force_threshold,
        37.0,
    )
    self.assertEqual(
        got_params.excessive_torque_threshold,
        15.0,
    )

    np.testing.assert_array_equal(
        got_params.virtual_inertia, np.diag([17.0] * 3 + [18.0] * 3)
    )
    self.assertEqual(got_params.virtual_translational_inertia, 17.0)
    self.assertEqual(got_params.virtual_rotational_inertia, 18.0)

  def test_force_control_params_proto_is_correct(self):
    params = utils.ForceControlParams(
        sensed_wrench_deadband=data_types.Wrench(
            [1.0, 2.0, 3.0], [4.0, 5.0, 6.0]
        ),
        excessive_force_threshold=4.0,
        excessive_torque_threshold=5.0,
        virtual_translational_inertia=6.0,
        virtual_rotational_inertia=7.0,
    )

    compare.assertProto2Equal(
        self,
        params.proto(),
        force_control_settings_pb2.ForceControlSettings(
            sensed_wrench_deadband=cart_space_pb2.Wrench(
                x=1.0, y=2.0, z=3.0, rx=4.0, ry=5.0, rz=6.0
            ),
            excessive_force_threshold=4.0,
            excessive_torque_threshold=5.0,
            virtual_translational_inertia=6.0,
            virtual_rotational_inertia=7.0,
        ),
    )

  def test_projected_wrench_deadband_norm_returns_valid_force(self):
    self.assertEqual(
        utils.compute_projected_wrench_deadband_norm(
            sensed_wrench_deadband=data_types.Wrench([3.0, 2.0, 1.0]),
            motion_direction_in_base=np.array([2.0, 0.0, 0.0]),
        ),
        3.0,
    )

  def test_force_control_params_from_proto_round_trips(self):
    compare.assertProto2Equal(
        self,
        utils.ForceControlParams.from_proto(
            VALID_FORCE_CONTROL_SETTINGS
        ).proto(),
        VALID_FORCE_CONTROL_SETTINGS,
    )

  @hypothesis.given(
      direction=strategies.lists(
          strategies.floats(),
      )
  )
  @fuzz_settings()
  def test_projected_wrench_deadband_norm_raises_wrong_size_error(
      self, direction: list[float]
  ):
    hypothesis.assume(len(direction) != 3)

    direction_array = np.array(direction)

    with self.assertRaisesRegex(
        ValueError,
        "motion_direction_in_base has shape .*, should be ",
    ):
      utils.compute_projected_wrench_deadband_norm(
          sensed_wrench_deadband=data_types.Wrench([3.0, 2.0, 1.0]),
          motion_direction_in_base=direction_array,
      )

  def test_projected_wrench_deadband_norm_raises__zero_error(self):
    with self.assertRaisesRegex(
        ValueError,
        "motion_direction_in_base cannot be the zero vector.",
    ):
      utils.compute_projected_wrench_deadband_norm(
          sensed_wrench_deadband=data_types.Wrench([3.0, 2.0, 1.0]),
          motion_direction_in_base=np.array([0.0, 0.0, 0.0]),
      )

  @parameterized.named_parameters(
      dict(
          testcase_name="overwrites_all",
          limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[0.0, 0.0, 0.0],
              max_translational_position=[0.0, 0.0, 0.0],
              min_translational_velocity=[0.0, 0.0, 0.0],
              max_translational_velocity=[0.0, 0.0, 0.0],
              min_translational_acceleration=[0.0, 0.0, 0.0],
              max_translational_acceleration=[0.0, 0.0, 0.0],
          ),
          other_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_velocity=[-1.1, -2.2, -3.3],
              max_translational_velocity=[1.1, 2.2, 3.3],
              min_translational_acceleration=[-2.1, 2.2, 2.3],
              max_translational_acceleration=[-3.1, 3.2, 3.3],
              max_rotational_velocity=5.1,
              max_rotational_acceleration=5.2,
              max_rotational_jerk=5.3,
          ),
          want_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_velocity=[-1.1, -2.2, -3.3],
              max_translational_velocity=[1.1, 2.2, 3.3],
              min_translational_acceleration=[-2.1, 2.2, 2.3],
              max_translational_acceleration=[-3.1, 3.2, 3.3],
              max_rotational_velocity=5.1,
              max_rotational_acceleration=5.2,
              max_rotational_jerk=5.3,
          ),
      ),
      dict(
          testcase_name="translational_position_added",
          limits=cart_space_pb2.CartesianLimits(
              min_translational_velocity=[0.1, 0.2, 0.3],
              max_translational_velocity=[1.0, 2.0, 3.0],
          ),
          other_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
          ),
          want_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_velocity=[0.1, 0.2, 0.3],
              max_translational_velocity=[1.0, 2.0, 3.0],
          ),
      ),
      dict(
          testcase_name="translational_velocity_added",
          limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
          ),
          other_limits=cart_space_pb2.CartesianLimits(
              min_translational_velocity=[0.1, 0.2, 0.3],
              max_translational_velocity=[1.0, 2.0, 3.0],
          ),
          want_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_velocity=[0.1, 0.2, 0.3],
              max_translational_velocity=[1.0, 2.0, 3.0],
          ),
      ),
      dict(
          testcase_name="translational_acceleration_added",
          limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
          ),
          other_limits=cart_space_pb2.CartesianLimits(
              min_translational_acceleration=[0.1, 0.2, 0.3],
              max_translational_acceleration=[1.0, 2.0, 3.0],
          ),
          want_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_acceleration=[0.1, 0.2, 0.3],
              max_translational_acceleration=[1.0, 2.0, 3.0],
          ),
      ),
      dict(
          testcase_name="translational_jerk_added",
          limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
          ),
          other_limits=cart_space_pb2.CartesianLimits(
              min_translational_jerk=[0.1, 0.2, 0.3],
              max_translational_jerk=[1.0, 2.0, 3.0],
          ),
          want_limits=cart_space_pb2.CartesianLimits(
              min_translational_position=[-0.1, -0.2, -0.3],
              max_translational_position=[0.1, 0.2, 0.3],
              min_translational_jerk=[0.1, 0.2, 0.3],
              max_translational_jerk=[1.0, 2.0, 3.0],
          ),
      ),
  )
  def test_merge_cartesian_limits_replaces_fields(
      self,
      limits: cart_space_pb2.CartesianLimits,
      other_limits: cart_space_pb2.CartesianLimits,
      want_limits: cart_space_pb2.CartesianLimits,
  ):
    utils.merge_cartesian_limits(limits, other_limits)

    compare.assertProto2Equal(self, limits, want_limits)


if __name__ == "__main__":
  absltest.main()
