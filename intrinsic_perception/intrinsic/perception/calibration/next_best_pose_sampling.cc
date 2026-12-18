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

#include "intrinsic/perception/calibration/next_best_pose_sampling.h"

#include <vector>

#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/calibration/next_best_pose_sampling_internal.h"
#include "intrinsic/perception/calibration/next_best_pose_sampling_types.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic::perception {

absl::StatusOr<std::vector<NextBestPoseCandidate>>
SuggestNextBestPosesForIntrinsicCalibration(
    const NextBestPoseSamplerConfig& config, const CameraParams& camera_params,
    absl::Span<const NextBestPoseCommittedView> committed_views,
    absl::Span<const Pose3d> rejected_poses, NextBestPoseSamplingMode mode) {
  INTR_ASSIGN_OR_RETURN(internal::NextBestPoseSamplerEngine engine,
                        internal::NextBestPoseSamplerEngine::Create(config));
  for (const Pose3d& rejected_pose : rejected_poses) {
    engine.RecordRejectedPose(rejected_pose);
  }
  const bool need_objective = mode != NextBestPoseSamplingMode::kForceRandom &&
                              static_cast<int>(committed_views.size()) >=
                                  config.options.num_bootstrap_poses;
  const internal::IntrinsicNextBestPoseObjective objective(
      camera_params, need_objective
                         ? committed_views
                         : absl::Span<const NextBestPoseCommittedView>{});
  return engine.SuggestCandidates(
      camera_params, objective, static_cast<int>(committed_views.size()), mode);
}

}  // namespace intrinsic::perception
