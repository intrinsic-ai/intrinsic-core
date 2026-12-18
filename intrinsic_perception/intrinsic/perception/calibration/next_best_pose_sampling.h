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

#ifndef INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_H_
#define INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_H_

// Next-best-pose sampling for adaptive camera calibration.
//
// Re-exports shared calibration types from `next_best_pose_sampling_types.h`
// and exposes stateless candidate suggestion for intrinsic calibration. The
// internal sampling/ISRES engine is decoupled from the Fisher-information
// objective so additional calibration objectives (e.g. hand-eye or joint
// next-best-pose calibration) can reuse it without expanding this public
// surface.

#include <vector>

#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/calibration/next_best_pose_sampling_types.h"  // IWYU pragma: export
#include "intrinsic/perception/core/camera_params.h"

namespace intrinsic::perception {

// Suggests a ranked batch of diverse robot flange poses (`base_t_flange`) for
// adaptive intrinsic calibration. Uses random admissible bootstrap until at
// least `config.options.num_bootstrap_poses` committed views exist (or when
// `mode == kForceRandom`), then runs NLopt GN_ISRES minimizing the exact
// Schur-complement intrinsics covariance trace while excluding neighborhoods
// around `rejected_poses`. Image dimensions are taken from
// `camera_params.Dimensions()`.
//
// Each call seeds a fresh RNG directly from `config.seed` when provided, so
// repeated bootstrap or `kForceRandom` calls with the same fixed `seed` and
// `rejected_poses` deterministically return identical candidates. Callers
// invoking this across multiple iterations should vary `config.seed` per call
// or pass previously visited/rejected poses in `rejected_poses`.
absl::StatusOr<std::vector<NextBestPoseCandidate>>
SuggestNextBestPosesForIntrinsicCalibration(
    const NextBestPoseSamplerConfig& config, const CameraParams& camera_params,
    absl::Span<const NextBestPoseCommittedView> committed_views,
    absl::Span<const Pose3d> rejected_poses = {},
    NextBestPoseSamplingMode mode = NextBestPoseSamplingMode::kAuto);

}  // namespace intrinsic::perception

#endif  // INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_H_
