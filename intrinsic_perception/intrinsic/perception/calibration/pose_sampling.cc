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

#include "intrinsic/perception/calibration/pose_sampling.h"

#include <optional>
#include <vector>

#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/units.h"

namespace intrinsic::perception {

eigenmath::Matrix3d ComputeLookAtRotation(
    const eigenmath::Vector3d& position, const eigenmath::Vector3d& target,
    const eigenmath::Matrix3d& start_rotation, std::optional<double> z_sign) {
  eigenmath::Vector3d z = target - position;
  const double z_norm = z.norm();
  if (z_norm < 1e-9) {
    z = start_rotation.col(2);
  } else {
    z /= z_norm;
    const double sign = z_sign.has_value()
                            ? (*z_sign >= 0.0 ? 1.0 : -1.0)
                            : (z.dot(start_rotation.col(2)) < 0.0 ? -1.0 : 1.0);
    z *= sign;
  }
  eigenmath::Vector3d x = start_rotation.col(1).cross(z);
  double x_norm = x.norm();
  if (x_norm < 1e-9) {
    x = start_rotation.col(0).cross(z);
    x_norm = x.norm();
  }
  x /= x_norm;
  eigenmath::Matrix3d rot;
  rot.col(0) = x;
  rot.col(1) = z.cross(x).normalized();
  rot.col(2) = z;
  return rot;
}

Pose3d ComputeLookAtPoseWithEulerPerturbation(
    const eigenmath::Vector3d& pivot_position_in_base,
    const eigenmath::Vector3d& look_at_target_in_base,
    const eigenmath::Matrix3d& start_rotation, double tilt_x_rad,
    double tilt_y_rad, double roll_rad, std::optional<double> z_sign,
    const eigenmath::Vector3d& pivot_in_attached) {
  eigenmath::Matrix3d rotation = ComputeLookAtRotation(
      pivot_position_in_base, look_at_target_in_base, start_rotation, z_sign);
  rotation =
      rotation *
      eigenmath::AngleAxisd(tilt_x_rad, eigenmath::Vector3d::UnitX()).matrix() *
      eigenmath::AngleAxisd(tilt_y_rad, eigenmath::Vector3d::UnitY()).matrix() *
      eigenmath::AngleAxisd(roll_rad, eigenmath::Vector3d::UnitZ()).matrix();
  return Pose3d(rotation,
                pivot_position_in_base - rotation * pivot_in_attached);
}

std::vector<Pose3d> BuildPreCalibrationPoses(
    const Pose3d& base_t_flange_initial, double max_distance,
    double max_angle_degrees) {
  const std::vector<eigenmath::Vector3d> offsets = {
      eigenmath::Vector3d(1, 0, 0),       eigenmath::Vector3d(0, 1, 0),
      eigenmath::Vector3d(0, 0, 1),       eigenmath::Vector3d(-1, 0, 0),
      eigenmath::Vector3d(0, -1, 0),      eigenmath::Vector3d(0, 0, -1),
      eigenmath::Vector3d(0.5, 0.5, 0.5), eigenmath::Vector3d(-0.5, -0.5, -0.5),
  };
  std::vector<Pose3d> poses;
  poses.reserve(offsets.size());
  for (const auto& offset : offsets) {
    // Offsets are applied to the flange pose in base frame because the
    // calibration object pose cannot be assumed accurate during pre-calib.
    const eigenmath::Matrix3d rot_offset =
        eigenmath::AngleAxisd(DegToRad(max_angle_degrees), offset.normalized())
            .matrix();
    poses.emplace_back(
        rot_offset * base_t_flange_initial.rotationMatrix(),
        max_distance * offset + base_t_flange_initial.translation());
  }
  return poses;
}

}  // namespace intrinsic::perception
