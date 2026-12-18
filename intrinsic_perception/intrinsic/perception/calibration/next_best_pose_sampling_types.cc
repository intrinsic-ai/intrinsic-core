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

#include "intrinsic/perception/calibration/next_best_pose_sampling_types.h"

#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/proto/v1/camera_setup.pb.h"

namespace intrinsic::perception {

Pose3d NextBestPoseSceneGeometry::CameraTBoard(
    const Pose3d& base_t_attached) const {
  if (camera_setup == intrinsic_proto::perception::v1::CAMERA_SETUP_MOVING) {
    return base_t_attached.inverse() * base_t_stationary;
  }
  return base_t_stationary.inverse() * base_t_attached;
}

Pose3d NextBestPoseSceneGeometry::BaseTFlange(
    const Pose3d& base_t_attached) const {
  return base_t_attached * flange_t_attached.inverse();
}

eigenmath::Vector3d NextBestPoseSceneGeometry::LookAtTargetInBase() const {
  if (camera_setup == intrinsic_proto::perception::v1::CAMERA_SETUP_MOVING) {
    return base_t_stationary * board_center;
  }
  return base_t_stationary.translation();
}

eigenmath::Vector3d NextBestPoseSceneGeometry::PivotInAttached() const {
  if (camera_setup ==
      intrinsic_proto::perception::v1::CAMERA_SETUP_STATIONARY) {
    return board_center;
  }
  return eigenmath::Vector3d::Zero();
}

}  // namespace intrinsic::perception
