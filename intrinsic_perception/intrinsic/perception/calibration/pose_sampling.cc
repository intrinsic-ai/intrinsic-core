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

#include <vector>

#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/units.h"

namespace intrinsic::perception {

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
