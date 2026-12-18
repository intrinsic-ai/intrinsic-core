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

#ifndef INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_TYPES_H_
#define INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_TYPES_H_

// Shared public data types for next-best-pose camera calibration.
// External consumers should include `next_best_pose_sampling.h`.

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/proto/v1/camera_setup.pb.h"

namespace intrinsic::perception {

// Static scene geometry mapping attached-frame poses to robot flange poses and
// camera-to-board poses. Board transforms are expressed in the OpenCV ChArUco
// pattern frame (matching `PatternDetection.marker_points`).
struct NextBestPoseSceneGeometry {
  // Returns the board (OpenCV pattern frame) pose in the camera frame for the
  // given `base_t_attached` pose (camera pose in base for MOVING, pattern pose
  // in base for STATIONARY).
  [[nodiscard]] Pose3d CameraTBoard(const Pose3d& base_t_attached) const;

  // Returns the robot flange pose in the base frame corresponding to
  // `base_t_attached`.
  [[nodiscard]] Pose3d BaseTFlange(const Pose3d& base_t_attached) const;

  // Returns the 3D point in the robot base frame that the attached frame looks
  // toward: the board center for MOVING cameras, or the stationary camera
  // origin for STATIONARY cameras.
  [[nodiscard]] eigenmath::Vector3d LookAtTargetInBase() const;

  // Returns the pivot point expressed in the attached frame around which the
  // sampling cuboid and look-at/tilt/roll rotations operate: `board_center`
  // for STATIONARY cameras (where the attached frame origin is the outer
  // ChArUco square corner) and zero for MOVING cameras.
  [[nodiscard]] eigenmath::Vector3d PivotInAttached() const;

  intrinsic_proto::perception::v1::CameraSetup camera_setup =
      intrinsic_proto::perception::v1::CAMERA_SETUP_MOVING;
  // base_t_pattern for MOVING, base_t_camera for STATIONARY.
  Pose3d base_t_stationary;
  // Pose of attached object in robot base frame at the start configuration.
  Pose3d base_t_attached_start;
  // flange_t_camera for MOVING, flange_t_pattern for STATIONARY.
  Pose3d flange_t_attached;
  // Board center in the OpenCV pattern frame.
  eigenmath::Vector3d board_center = eigenmath::Vector3d::Zero();
};

// Workspace bounds, view-admissibility constraints, and ISRES optimizer options
// for next-best-pose sampling.
struct NextBestPoseSamplerOptions {
  eigenmath::Vector3d cuboid_halfsize_m{0.15, 0.15, 0.10};
  double min_distance_m = 0.05;
  double max_distance_m = std::numeric_limits<double>::infinity();
  // Minimum viewing incidence angle (degrees) between the camera-to-board ray
  // and board normal (in [0, max_incidence_deg)).
  double min_tilt_deg = 0.0;
  // Maximum look-at tilt perturbation in degrees (in [0, 90); 0 pins tilt).
  double max_tilt_deg = 25.0;
  // Maximum look-at roll perturbation in degrees (in [0, 180]; 0 pins roll).
  double max_roll_deg = 35.0;
  // Maximum front-facing viewing incidence angle in degrees relative to the
  // board normal (in (0, 90)); rejects back-facing and extreme grazing views.
  double max_incidence_deg = 75.0;
  double min_visible_fraction = 0.6;
  double image_margin_px = 50.0;

  int num_bootstrap_poses = 3;
  int max_evaluations = 1000;
  // Optional absolute objective tolerance for NLopt ISRES (0 disables early
  // ftol termination so `max_evaluations` governs the search budget).
  double ftol_abs = 0.0;
  int max_candidates = 40;
  double rejected_exclusion_radius = 0.1;
  double min_candidate_separation = 0.12;
  int bootstrap_max_tries = 2000;
};

// Configuration shared across next-best-pose calibration objectives.
struct NextBestPoseSamplerConfig {
  NextBestPoseSceneGeometry scene;
  NextBestPoseSamplerOptions options;
  std::vector<eigenmath::Vector3d> board_corners;
  std::optional<int32_t> seed;
};

// Candidate-generation mode for next-best-pose suggestion functions.
enum class NextBestPoseSamplingMode {
  // Uses random bootstrap until `num_bootstrap_poses` committed views exist,
  // then runs ISRES optimization minimizing the calibration objective.
  kAuto,
  // Always samples admissible random poses (e.g., fallback after IK failure).
  kForceRandom,
};

// A ranked candidate pose proposed by next-best-pose optimization or random
// bootstrap.
struct NextBestPoseCandidate {
  Pose3d base_t_flange;
  // Evaluated objective value (lower is better), or std::nullopt for bootstrap
  // / random fallback candidates.
  std::optional<double> cost;
  bool is_bootstrap = false;
};

// One committed intrinsic calibration view: measured camera_t_board (from
// solvePnP) and the 3D board points that were actually observed in the image.
struct NextBestPoseCommittedView {
  Pose3d camera_t_board;
  std::vector<eigenmath::Vector3d> object_points;
};

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_TYPES_H_
