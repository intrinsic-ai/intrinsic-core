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

#ifndef INTRINSIC_PERCEPTION_CALIBRATION_POSE_SAMPLING_H_
#define INTRINSIC_PERCEPTION_CALIBRATION_POSE_SAMPLING_H_

#include <optional>
#include <vector>

#include "absl/random/random.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"

namespace intrinsic::perception {

template <typename URBG = absl::BitGen>
eigenmath::Vector3d GenerateRandomVector3d(double min = 0.0, double max = 1.0,
                                           URBG&& bitgen = URBG()) {
  return eigenmath::Vector3d(absl::Uniform(bitgen, min, max),
                             absl::Uniform(bitgen, min, max),
                             absl::Uniform(bitgen, min, max));
}

struct SampleRandomPoseParams {
  eigenmath::Vector3d sample_box_halfsize;
  double rotation_randomization_angle_radians = 0;
  double rotation_randomization_roll_angle_radians = 0;
};

// Computes a look-at rotation matrix whose Z axis aligns with `target -
// position` (or `start_rotation.col(2)` when `target` and `position` coincide),
// with X/Y aligned to `start_rotation`. If `z_sign` is specified, multiplies
// the look-at Z direction by +1 (>= 0) or -1 (< 0); otherwise preserves the
// sign of `(target - position).dot(start_rotation.col(2))`.
[[nodiscard]] eigenmath::Matrix3d ComputeLookAtRotation(
    const eigenmath::Vector3d& position, const eigenmath::Vector3d& target,
    const eigenmath::Matrix3d& start_rotation,
    std::optional<double> z_sign = std::nullopt);

// Computes the pose of an attached frame given a pivot position in base,
// look-at target in base, nominal orientation, intrinsic XYZ tilt/roll
// perturbations in radians (`tilt_x_rad`, `tilt_y_rad`, `roll_rad`), optional
// fixed look-at Z sign, and optional `pivot_in_attached` offset (e.g., board
// center in the OpenCV pattern frame).
[[nodiscard]] Pose3d ComputeLookAtPoseWithEulerPerturbation(
    const eigenmath::Vector3d& pivot_position_in_base,
    const eigenmath::Vector3d& look_at_target_in_base,
    const eigenmath::Matrix3d& start_rotation, double tilt_x_rad,
    double tilt_y_rad, double roll_rad,
    std::optional<double> z_sign = std::nullopt,
    const eigenmath::Vector3d& pivot_in_attached = eigenmath::Vector3d::Zero());

// Samples random poses for the flange, returns ie. base_t_flange_sampled.
// Parameters:
// sample_box_halfsize is interpreted as aligned with the base
// coordinate frame, and it relates to translation of the attached object.
// Rotation angles are interpreted in the coordinate frame of the attached
// object, after the attached object (camera, calibration pattern) has been
// translated to the sampled location and its viewing direction (Z) has been
// pointed toward the center of the stationary object.
template <typename URBG = absl::BitGen>
Pose3d SampleRandomPose(const Pose3d& base_t_flange,
                        const Pose3d& flange_t_attached_object,
                        const Pose3d& base_t_stationary_object,
                        const SampleRandomPoseParams& params,
                        URBG&& bitgen = URBG()) {
  // Get all transforms to base reference frame for simplicity.
  const Pose3d base_t_attached_object =
      base_t_flange * flange_t_attached_object;

  const eigenmath::Vector3d offset_uniform =
      GenerateRandomVector3d(0, 1, bitgen);
  const eigenmath::Vector3d offset =
      -params.sample_box_halfsize +
      2 * offset_uniform.cwiseProduct(params.sample_box_halfsize);

  // Offset is multiplied from the left, since it is expected to be expressed
  // in relation to the base frame.
  const Pose3d base_t_attached_object_offset =
      Pose3d(offset) * base_t_attached_object;

  // Apply random tilting around the two axes orthogonal to the viewing
  // direction, and a random rotation around the viewing axis.
  const double rotation_randomization =
      params.rotation_randomization_angle_radians;
  const double tilt_angle_x =
      absl::Uniform(bitgen, -rotation_randomization, rotation_randomization);
  const double tilt_angle_y =
      absl::Uniform(bitgen, -rotation_randomization, rotation_randomization);

  const double rotation_z_max_rad =
      params.rotation_randomization_roll_angle_radians;
  const double tilt_angle_z =
      absl::Uniform(bitgen, -rotation_z_max_rad, rotation_z_max_rad);

  const Pose3d base_t_attached_object_sampled =
      ComputeLookAtPoseWithEulerPerturbation(
          base_t_attached_object_offset.translation(),
          base_t_stationary_object.translation(),
          base_t_attached_object_offset.rotationMatrix(), tilt_angle_x,
          tilt_angle_y, tilt_angle_z);

  // Return the transformation w.r.t. the flange reference frame.
  return base_t_attached_object_sampled * flange_t_attached_object.inverse();
}

// Generates the 8 deterministic flange-offset poses around
// `base_t_flange_initial` used for local pre-calibration.
[[nodiscard]] std::vector<Pose3d> BuildPreCalibrationPoses(
    const Pose3d& base_t_flange_initial, double max_distance,
    double max_angle_degrees);

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_CALIBRATION_POSE_SAMPLING_H_
