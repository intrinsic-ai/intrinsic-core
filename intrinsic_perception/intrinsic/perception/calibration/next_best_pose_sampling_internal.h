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

#ifndef INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_INTERNAL_H_
#define INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_INTERNAL_H_

// Internal next-best-pose engine, objective abstraction, and Fisher-information
// math exposed for unit tests and future next-best-pose objectives (e.g.
// hand-eye next-best-pose).

#include <limits>
#include <optional>
#include <random>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/calibration/next_best_pose_sampling_types.h"
#include "intrinsic/perception/core/camera_params.h"

namespace intrinsic::perception::internal {

// Normalized 6-DOF pose parameter vector in [0, 1]^6 encoding:
//   [0..2]: normalized [x, y, z] position of the attached pivot within the
//           sampling cuboid,
//   [3..4]: normalized [tilt_x, tilt_y] relative to the look-at rotation,
//   [5]:    normalized roll angle about the look-at Z axis.
using NextBestPoseParamVector = Eigen::Matrix<double, 6, 1>;

// Computes the (2N x (6 + n_intr)) projection Jacobian for the given 3D object
// points using OpenCV's `projectPoints` (padded to at least 5 distortion
// coeffs).
absl::StatusOr<eigenmath::MatrixXd> ComputeProjectionJacobian(
    absl::Span<const eigenmath::Vector3d> object_points,
    const Pose3d& camera_t_board, const CameraParams& camera_params);

// Exact Schur-complement intrinsics Fisher information matrix
// (U - W V^{-1} W^T) computed via column-pivoted Householder QR on the
// extrinsic block J_e (avoiding squaring cond(J_e) and guaranteeing PSD).
[[nodiscard]] std::optional<eigenmath::MatrixXd> ComputeSingleViewSchurInfo(
    const eigenmath::MatrixXd& jacobian);

// Calibration Wizard cost: trace(total_info^{-1}), or std::nullopt if
// `total_info` is empty, non-square, non-finite, or not SPD.
[[nodiscard]] std::optional<double> ComputeIntrinsicsCovarianceTrace(
    const eigenmath::MatrixXd& total_info);

// Calibration-objective interface plugged into `NextBestPoseSamplerEngine`.
// Decouples the shared search space, visibility filter, rejection exclusion,
// bootstrap, ISRES loop, and diverse shortlist selection from
// objective-specific math (intrinsic Schur-complement A-optimality vs. hand-eye
// D-optimality, etc.).
class NextBestPoseObjective {
 public:
  virtual ~NextBestPoseObjective() = default;

  // Returns true if committed calibration data is sufficient to run
  // optimization (false falls back to random bootstrap).
  [[nodiscard]] virtual bool ReadyForOptimization() const = 0;

  // Evaluates an admissible candidate view (lower is better; may be negative,
  // e.g. -logdet for D-optimal hand-eye objectives). Returns std::nullopt if
  // the candidate is numerically degenerate or infeasible.
  [[nodiscard]] virtual std::optional<double> Evaluate(
      const Pose3d& base_t_flange, const Pose3d& camera_t_board,
      absl::Span<const eigenmath::Vector3d> visible_points) const = 0;
};

// A-optimal intrinsic calibration objective minimizing the trace of the
// Schur-complement intrinsics covariance matrix.
class IntrinsicNextBestPoseObjective final : public NextBestPoseObjective {
 public:
  IntrinsicNextBestPoseObjective(
      const CameraParams& camera_params,
      absl::Span<const NextBestPoseCommittedView> committed_views);

  [[nodiscard]] bool ReadyForOptimization() const override {
    return committed_info_.rows() > 0;
  }

  [[nodiscard]] std::optional<double> Evaluate(
      const Pose3d& base_t_flange, const Pose3d& camera_t_board,
      absl::Span<const eigenmath::Vector3d> visible_points) const override;

  [[nodiscard]] const eigenmath::MatrixXd& committed_info() const {
    return committed_info_;
  }

 private:
  CameraParams camera_params_;
  eigenmath::MatrixXd committed_info_;
};

// Objective-agnostic next-best-pose sampling engine.
class NextBestPoseSamplerEngine {
 public:
  static absl::StatusOr<NextBestPoseSamplerEngine> Create(
      NextBestPoseSamplerConfig config);

  // Maps normalized parameters in [0, 1]^6 to `base_t_attached`.
  [[nodiscard]] Pose3d BaseTAttachedFromParameters(
      const NextBestPoseParamVector& p) const;

  // Inverse mapping from `base_t_flange` to normalized parameters in the
  // sampler's cuboid + look-at parameterization.
  [[nodiscard]] NextBestPoseParamVector ParametersFromBaseTFlange(
      const Pose3d& base_t_flange) const;

  // Returns visible 3D board corners if the view satisfies distance,
  // front-facing incidence, tilt, center-in-frame, and minimum visible corner
  // count (`min_corners()`) constraints; std::nullopt otherwise.
  [[nodiscard]] std::optional<std::vector<eigenmath::Vector3d>>
  VisibleObjectPointsIfAdmissible(const Pose3d& camera_t_board,
                                  const CameraParams& camera_params) const;

  // Suggests a ranked batch of diverse candidate poses using `objective`.
  absl::StatusOr<std::vector<NextBestPoseCandidate>> SuggestCandidates(
      const CameraParams& camera_params, const NextBestPoseObjective& objective,
      int num_committed_views,
      NextBestPoseSamplingMode mode = NextBestPoseSamplingMode::kAuto);

  void RecordRejected(const NextBestPoseParamVector& parameters);
  void RecordRejectedPose(const Pose3d& base_t_flange);

  [[nodiscard]] int min_corners() const { return min_corners_; }
  [[nodiscard]] double look_at_z_sign() const { return look_at_z_sign_; }
  [[nodiscard]] const NextBestPoseSceneGeometry& scene() const {
    return scene_;
  }

 private:
  struct EvaluatedCandidate {
    double cost = std::numeric_limits<double>::infinity();
    NextBestPoseParamVector parameters = NextBestPoseParamVector::Zero();
  };
  struct OptimizationContext;

  NextBestPoseSamplerEngine(NextBestPoseSceneGeometry scene,
                            NextBestPoseSamplerOptions options,
                            std::vector<eigenmath::Vector3d> board_corners,
                            int min_corners, std::mt19937 rng);

  [[nodiscard]] NextBestPoseParamVector CanonicalizeParameters(
      NextBestPoseParamVector p) const;
  NextBestPoseParamVector SampleRandomParameters();
  [[nodiscard]] bool IsNearExcluded(
      const NextBestPoseParamVector& p,
      absl::Span<const NextBestPoseParamVector> extra_excluded = {}) const;
  std::optional<NextBestPoseParamVector> SampleAdmissibleRandomParameters(
      const CameraParams& camera_params,
      absl::Span<const NextBestPoseParamVector> extra_excluded = {});
  [[nodiscard]] NextBestPoseCandidate MakeCandidate(
      const NextBestPoseParamVector& p, std::optional<double> cost,
      bool is_bootstrap) const;
  absl::StatusOr<std::vector<NextBestPoseCandidate>> SuggestBootstrapCandidates(
      const CameraParams& camera_params,
      const std::optional<NextBestPoseParamVector>& seed_params = std::nullopt);
  static double IsresObjective(unsigned n, const double* x, double* grad,
                               void* data);
  absl::StatusOr<std::vector<EvaluatedCandidate>> RunIsresOptimization(
      const CameraParams& camera_params, const NextBestPoseObjective& objective,
      const std::optional<NextBestPoseParamVector>& start_params);
  [[nodiscard]] std::vector<NextBestPoseCandidate> SelectDiverseCandidates(
      std::vector<EvaluatedCandidate>& evaluated) const;

  NextBestPoseSceneGeometry scene_;
  NextBestPoseSamplerOptions options_;
  std::vector<eigenmath::Vector3d> board_corners_;
  eigenmath::Vector3d pivot_in_attached_;
  eigenmath::Vector3d cuboid_min_;
  eigenmath::Vector3d cuboid_max_;
  eigenmath::Matrix3d start_rotation_;
  eigenmath::Vector3d look_at_target_;
  double look_at_z_sign_ = 1.0;
  int min_corners_ = 6;
  std::mt19937 rng_;
  std::vector<NextBestPoseParamVector> rejected_params_;
};

}  // namespace intrinsic::perception::internal

#endif  // INTRINSIC_PERCEPTION_CALIBRATION_NEXT_BEST_POSE_SAMPLING_INTERNAL_H_
