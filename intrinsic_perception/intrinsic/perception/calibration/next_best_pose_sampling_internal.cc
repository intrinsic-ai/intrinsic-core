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

#include "intrinsic/perception/calibration/next_best_pose_sampling_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "Eigen/Cholesky"
#include "Eigen/QR"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/math/units.h"
#include "intrinsic/perception/calibration/next_best_pose_sampling_types.h"
#include "intrinsic/perception/calibration/pose_sampling.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/distortion_params.h"
#include "intrinsic/perception/core/opencv_wrapper.h"
#include "intrinsic/perception/core/pose_utils.h"
#include "intrinsic/perception/proto/v1/camera_setup.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "nlopt.h"
#include "opencv2/calib3d.hpp"
#include "opencv2/core/eigen.hpp"
#include "opencv2/core/mat.hpp"
#include "opencv2/core/types.hpp"

namespace intrinsic::perception::internal {
namespace {

constexpr int kNumParams = 6;
constexpr int kNumExtrinsicParams = 6;
constexpr int kMinVisibleCorners = 6;
constexpr int kMinCommittedViewCorners = 4;
constexpr double kInfeasibleCost = std::numeric_limits<double>::max();
constexpr double kMinDepthMeters = 1e-3;

bool IsWithinRadius(const NextBestPoseParamVector& params,
                    absl::Span<const NextBestPoseParamVector> others,
                    double radius) {
  if (radius <= 0.0) {
    return false;
  }
  return std::ranges::any_of(others, [&](const NextBestPoseParamVector& o) {
    return (params - o).norm() < radius;
  });
}

struct NloptDeleter {
  void operator()(nlopt_opt opt) const { nlopt_destroy(opt); }
};
using NloptUniquePtr = std::unique_ptr<nlopt_opt_s, NloptDeleter>;

absl::Status CheckNloptResult(nlopt_result result, const char* call,
                              nlopt_opt opt = nullptr) {
  if (result > 0) {
    return absl::OkStatus();
  }
  const char* result_str = nlopt_result_to_string(result);
  const char* detail = opt != nullptr ? nlopt_get_errmsg(opt) : nullptr;
  const std::string msg =
      detail != nullptr
          ? absl::StrFormat("%s failed (%s: %s).", call,
                            result_str != nullptr ? result_str : "unknown",
                            detail)
          : absl::StrFormat("%s failed (%s, code %d).", call,
                            result_str != nullptr ? result_str : "unknown",
                            static_cast<int>(result));
  if (result == NLOPT_INVALID_ARGS) {
    return absl::InvalidArgumentError(msg);
  }
  if (result == NLOPT_OUT_OF_MEMORY) {
    return absl::ResourceExhaustedError(msg);
  }
  return absl::InternalError(msg);
}

// Pads distortion to at least 5 coeffs ([k1, k2, p1, p2, k3]) so
// `cv::projectPoints` produces a consistent intrinsic Jacobian column count.
std::pair<cv::Mat, cv::Mat> ToCvCameraMatrices(
    const CameraParams& camera_params) {
  cv::Mat camera_matrix = ToCvIntrinsicParams(camera_params.intrinsic_params);
  cv::Mat raw_dist = ToCvDistortionParams(
      camera_params.distortion_params.value_or(DistortionParams()));
  if (raw_dist.total() >= 5) {
    return {std::move(camera_matrix), std::move(raw_dist)};
  }
  cv::Mat padded(5, 1, CV_64F, cv::Scalar(0.0));
  for (int i = 0; i < static_cast<int>(raw_dist.total()); ++i) {
    padded.at<double>(i) = raw_dist.at<double>(i);
  }
  return {std::move(camera_matrix), std::move(padded)};
}

absl::StatusOr<std::vector<cv::Point2d>> ProjectPoints(
    absl::Span<const eigenmath::Vector3d> object_points,
    const Pose3d& camera_t_board, const CameraParams& camera_params,
    cv::Mat* jacobian_out = nullptr) {
  if (object_points.empty()) {
    return absl::InvalidArgumentError("object_points cannot be empty.");
  }
  const std::vector<cv::Point3d> cv_points = ToCvPoints3d(object_points);
  auto [camera_matrix, dist_coeffs] = ToCvCameraMatrices(camera_params);
  auto [rvec, tvec] = PoseToCvRvecTvec(camera_t_board);
  std::vector<cv::Point2d> projected;
  INTR_RETURN_IF_ERROR(TryCatchCvFunction([&]() {
    if (jacobian_out != nullptr) {
      cv::projectPoints(cv_points, rvec, tvec, camera_matrix, dist_coeffs,
                        projected, *jacobian_out);
    } else {
      cv::projectPoints(cv_points, rvec, tvec, camera_matrix, dist_coeffs,
                        projected);
    }
  }));
  return projected;
}

double ComputeInitialLookAtZSign(const NextBestPoseSceneGeometry& scene,
                                 const eigenmath::Vector3d& start_pivot_pos,
                                 const eigenmath::Vector3d& look_at_target) {
  const double initial_dot =
      (look_at_target - start_pivot_pos)
          .dot(scene.base_t_attached_start.rotationMatrix().col(2));
  if (std::abs(initial_dot) > 1e-9) {
    return initial_dot > 0.0 ? 1.0 : -1.0;
  }
  return scene.camera_setup ==
                 intrinsic_proto::perception::v1::CAMERA_SETUP_MOVING
             ? 1.0
             : -1.0;
}

}  // namespace

absl::StatusOr<eigenmath::MatrixXd> ComputeProjectionJacobian(
    absl::Span<const eigenmath::Vector3d> object_points,
    const Pose3d& camera_t_board, const CameraParams& camera_params) {
  cv::Mat cv_jacobian;
  INTR_RETURN_IF_ERROR(
      ProjectPoints(object_points, camera_t_board, camera_params, &cv_jacobian)
          .status());
  if (cv_jacobian.empty() || cv_jacobian.type() != CV_64F ||
      cv_jacobian.cols <= kNumExtrinsicParams) {
    return absl::InternalError(
        absl::StrFormat("Unexpected OpenCV projection Jacobian shape [%d, %d].",
                        cv_jacobian.rows, cv_jacobian.cols));
  }
  // Pre-size `jacobian`: `eigenmath::MatrixXd` uses `Eigen::DontAlign`, which
  // binds to OpenCV's fixed-size `cv2eigen` overload that does not resize
  // `dst`.
  eigenmath::MatrixXd jacobian(cv_jacobian.rows, cv_jacobian.cols);
  cv::cv2eigen(cv_jacobian, jacobian);
  return jacobian;
}

std::optional<eigenmath::MatrixXd> ComputeSingleViewSchurInfo(
    const eigenmath::MatrixXd& jacobian) {
  if (jacobian.rows() <= kNumExtrinsicParams ||
      jacobian.cols() <= kNumExtrinsicParams || !jacobian.allFinite()) {
    return std::nullopt;
  }
  const int n_intr = static_cast<int>(jacobian.cols()) - kNumExtrinsicParams;
  const eigenmath::MatrixXd j_e = jacobian.leftCols(kNumExtrinsicParams);
  const eigenmath::MatrixXd j_i = jacobian.rightCols(n_intr);

  // Column-pivoted Householder QR on J_e avoids squaring cond(J_e) and
  // guarantees a positive semi-definite Schur complement by construction:
  //   U - W V^{-1} W^T = J_i^T (I - Q_1 Q_1^T) J_i = (Q_2^T J_i)^T (Q_2^T J_i).
  Eigen::ColPivHouseholderQR<eigenmath::MatrixXd> qr(j_e);
  if (qr.rank() < kNumExtrinsicParams) {
    return std::nullopt;
  }
  const eigenmath::MatrixXd q_t_ji = qr.householderQ().transpose() * j_i;
  const auto j_i_perp =
      q_t_ji.bottomRows(jacobian.rows() - kNumExtrinsicParams);
  const eigenmath::MatrixXd raw_info = j_i_perp.transpose() * j_i_perp;
  eigenmath::MatrixXd info = 0.5 * (raw_info + raw_info.transpose());
  if (!info.allFinite()) {
    return std::nullopt;
  }
  return info;
}

std::optional<double> ComputeIntrinsicsCovarianceTrace(
    const eigenmath::MatrixXd& total_info) {
  if (total_info.rows() == 0 || total_info.rows() != total_info.cols() ||
      !total_info.allFinite()) {
    return std::nullopt;
  }
  const eigenmath::MatrixXd sym = 0.5 * (total_info + total_info.transpose());
  Eigen::LLT<eigenmath::MatrixXd> llt(sym);
  if (llt.info() != Eigen::Success) {
    return std::nullopt;
  }
  const eigenmath::MatrixXd cov =
      llt.solve(eigenmath::MatrixXd::Identity(sym.rows(), sym.cols()));
  if (!cov.allFinite()) {
    return std::nullopt;
  }
  const double trace = cov.trace();
  if (!std::isfinite(trace) || trace <= 0.0) {
    return std::nullopt;
  }
  return trace;
}

IntrinsicNextBestPoseObjective::IntrinsicNextBestPoseObjective(
    const CameraParams& camera_params,
    absl::Span<const NextBestPoseCommittedView> committed_views)
    : camera_params_(camera_params) {
  for (const auto& view : committed_views) {
    if (static_cast<int>(view.object_points.size()) <
        kMinCommittedViewCorners) {
      continue;
    }
    auto jac = ComputeProjectionJacobian(view.object_points,
                                         view.camera_t_board, camera_params_);
    if (!jac.ok()) {
      continue;
    }
    auto info = ComputeSingleViewSchurInfo(*jac);
    if (!info.has_value()) {
      continue;
    }
    if (committed_info_.rows() == 0) {
      committed_info_ = *info;
    } else if (committed_info_.rows() == info->rows() &&
               committed_info_.cols() == info->cols()) {
      committed_info_ += *info;
    }
  }
}

std::optional<double> IntrinsicNextBestPoseObjective::Evaluate(
    const Pose3d& /*base_t_flange*/, const Pose3d& camera_t_board,
    absl::Span<const eigenmath::Vector3d> visible_points) const {
  if (!ReadyForOptimization()) {
    return std::nullopt;
  }
  auto jacobian =
      ComputeProjectionJacobian(visible_points, camera_t_board, camera_params_);
  if (!jacobian.ok()) {
    return std::nullopt;
  }
  auto cand_info = ComputeSingleViewSchurInfo(*jacobian);
  if (!cand_info.has_value() || cand_info->rows() != committed_info_.rows() ||
      cand_info->cols() != committed_info_.cols()) {
    return std::nullopt;
  }
  return ComputeIntrinsicsCovarianceTrace(committed_info_ + *cand_info);
}

absl::StatusOr<NextBestPoseSamplerEngine> NextBestPoseSamplerEngine::Create(
    NextBestPoseSamplerConfig config) {
  const auto setup = config.scene.camera_setup;
  if (setup != intrinsic_proto::perception::v1::CAMERA_SETUP_MOVING &&
      setup != intrinsic_proto::perception::v1::CAMERA_SETUP_STATIONARY) {
    return absl::InvalidArgumentError(
        "CameraSetup for Next-best-pose sampler must be MOVING or STATIONARY.");
  }
  if (!config.scene.board_center.allFinite()) {
    return absl::InvalidArgumentError("board_center must be finite.");
  }
  if (static_cast<int>(config.board_corners.size()) < kMinVisibleCorners) {
    return absl::InvalidArgumentError(absl::StrFormat(
        "Next-best-pose sampler requires at least %d board corners.",
        kMinVisibleCorners));
  }
  if (!std::ranges::all_of(
          config.board_corners,
          [](const eigenmath::Vector3d& c) { return c.allFinite(); })) {
    return absl::InvalidArgumentError("board_corners must all be finite.");
  }
  const NextBestPoseSamplerOptions& opts = config.options;
  if (!opts.cuboid_halfsize_m.allFinite() ||
      !(opts.cuboid_halfsize_m.minCoeff() > 0.0)) {
    return absl::InvalidArgumentError(
        "cuboid_halfsize_m must be finite and strictly positive in all 3 "
        "dimensions.");
  }
  if (!(opts.min_distance_m > 0.0 && std::isfinite(opts.min_distance_m)) ||
      std::isnan(opts.max_distance_m) ||
      !(opts.max_distance_m > opts.min_distance_m)) {
    return absl::InvalidArgumentError(
        "Next-best-pose bounds must satisfy 0 < min_distance_m < "
        "max_distance_m.");
  }
  if (!(opts.min_tilt_deg >= 0.0 && opts.min_tilt_deg < 90.0)) {
    return absl::InvalidArgumentError("min_tilt_deg must be in [0, 90).");
  }
  if (!(opts.max_tilt_deg >= 0.0 && opts.max_tilt_deg < 90.0)) {
    return absl::InvalidArgumentError("max_tilt_deg must be in [0, 90).");
  }
  if (!(opts.max_roll_deg >= 0.0 && opts.max_roll_deg <= 180.0)) {
    return absl::InvalidArgumentError("max_roll_deg must be in [0, 180].");
  }
  if (!(opts.max_incidence_deg > 0.0 && opts.max_incidence_deg < 90.0)) {
    return absl::InvalidArgumentError("max_incidence_deg must be in (0, 90).");
  }
  if (!(opts.min_tilt_deg < opts.max_incidence_deg)) {
    return absl::InvalidArgumentError(
        "min_tilt_deg must be strictly less than max_incidence_deg.");
  }
  if (!(opts.min_visible_fraction > 0.0 && opts.min_visible_fraction <= 1.0)) {
    return absl::InvalidArgumentError(
        "min_visible_fraction must be finite and in (0, 1].");
  }
  if (!(opts.image_margin_px >= 0.0 && std::isfinite(opts.image_margin_px))) {
    return absl::InvalidArgumentError(
        "image_margin_px must be finite and non-negative.");
  }
  if (opts.num_bootstrap_poses < 1 || opts.max_evaluations < 1 ||
      opts.max_candidates < 1 || opts.bootstrap_max_tries < 1) {
    return absl::InvalidArgumentError(
        "Next-best-pose optimizer counts (num_bootstrap_poses, "
        "max_evaluations, "
        "max_candidates, bootstrap_max_tries) must be positive.");
  }
  if (!(opts.ftol_abs >= 0.0 && std::isfinite(opts.ftol_abs)) ||
      !(opts.rejected_exclusion_radius >= 0.0 &&
        std::isfinite(opts.rejected_exclusion_radius)) ||
      !(opts.min_candidate_separation >= 0.0 &&
        std::isfinite(opts.min_candidate_separation))) {
    return absl::InvalidArgumentError(
        "Next-best-pose tolerances and radii must be finite and non-negative.");
  }

  const int num_corners = static_cast<int>(config.board_corners.size());
  const int min_corners = std::clamp(
      static_cast<int>(std::ceil(
          opts.min_visible_fraction * static_cast<double>(num_corners) - 1e-9)),
      kMinVisibleCorners, num_corners);

  std::mt19937 rng;
  if (config.seed.has_value()) {
    rng.seed(static_cast<uint32_t>(*config.seed));
  } else {
    std::random_device rd;
    rng.seed(rd());
  }

  return NextBestPoseSamplerEngine(std::move(config.scene), config.options,
                                   std::move(config.board_corners), min_corners,
                                   std::move(rng));
}

NextBestPoseSamplerEngine::NextBestPoseSamplerEngine(
    NextBestPoseSceneGeometry scene, NextBestPoseSamplerOptions options,
    std::vector<eigenmath::Vector3d> board_corners, int min_corners,
    std::mt19937 rng)
    : scene_(std::move(scene)),
      options_(options),
      board_corners_(std::move(board_corners)),
      pivot_in_attached_(scene_.PivotInAttached()),
      cuboid_min_(scene_.base_t_attached_start * pivot_in_attached_ -
                  options_.cuboid_halfsize_m),
      cuboid_max_(scene_.base_t_attached_start * pivot_in_attached_ +
                  options_.cuboid_halfsize_m),
      start_rotation_(scene_.base_t_attached_start.rotationMatrix()),
      look_at_target_(scene_.LookAtTargetInBase()),
      look_at_z_sign_(ComputeInitialLookAtZSign(
          scene_, scene_.base_t_attached_start * pivot_in_attached_,
          look_at_target_)),
      min_corners_(min_corners),
      rng_(std::move(rng)) {}

Pose3d NextBestPoseSamplerEngine::BaseTAttachedFromParameters(
    const NextBestPoseParamVector& p_in) const {
  const NextBestPoseParamVector p = p_in.cwiseMax(0.0).cwiseMin(1.0);
  const eigenmath::Vector3d pivot_position =
      cuboid_min_ + p.head<3>().cwiseProduct(cuboid_max_ - cuboid_min_);

  const double max_tilt = DegToRad(options_.max_tilt_deg);
  const double max_roll = DegToRad(options_.max_roll_deg);
  const double tilt_x = (2.0 * p[3] - 1.0) * max_tilt;
  const double tilt_y = (2.0 * p[4] - 1.0) * max_tilt;
  const double roll = (2.0 * p[5] - 1.0) * max_roll;

  return ComputeLookAtPoseWithEulerPerturbation(
      pivot_position, look_at_target_, start_rotation_, tilt_x, tilt_y, roll,
      look_at_z_sign_, pivot_in_attached_);
}

NextBestPoseParamVector NextBestPoseSamplerEngine::ParametersFromBaseTFlange(
    const Pose3d& base_t_flange) const {
  const Pose3d base_t_attached = base_t_flange * scene_.flange_t_attached;
  const eigenmath::Vector3d pivot_pos = base_t_attached * pivot_in_attached_;
  const eigenmath::Vector3d span = cuboid_max_ - cuboid_min_;
  NextBestPoseParamVector p;
  p.head<3>() = (pivot_pos - cuboid_min_).cwiseQuotient(span);

  const eigenmath::Matrix3d r_look = ComputeLookAtRotation(
      pivot_pos, look_at_target_, start_rotation_, look_at_z_sign_);
  const eigenmath::Matrix3d r_rel =
      r_look.transpose() * base_t_attached.rotationMatrix();
  const Eigen::Vector3d euler_xyz = GetYawPitchRollFromRotationMatrix(r_rel);

  const double max_tilt = DegToRad(options_.max_tilt_deg);
  const double max_roll = DegToRad(options_.max_roll_deg);
  p[3] = max_tilt > 0.0 ? 0.5 + euler_xyz[0] / (2.0 * max_tilt) : 0.5;
  p[4] = max_tilt > 0.0 ? 0.5 + euler_xyz[1] / (2.0 * max_tilt) : 0.5;
  p[5] = max_roll > 0.0 ? 0.5 + euler_xyz[2] / (2.0 * max_roll) : 0.5;
  return p;
}

std::optional<std::vector<eigenmath::Vector3d>>
NextBestPoseSamplerEngine::VisibleObjectPointsIfAdmissible(
    const Pose3d& camera_t_board, const CameraParams& camera_params) const {
  const Dimensions& image_dimensions = camera_params.Dimensions();
  if (image_dimensions.cols <= 0 || image_dimensions.rows <= 0) {
    return std::nullopt;
  }

  const eigenmath::Vector3d center_in_cam =
      camera_t_board * scene_.board_center;
  if (!(center_in_cam.z() >= options_.min_distance_m &&
        center_in_cam.z() <= options_.max_distance_m)) {
    return std::nullopt;
  }

  // Signed front-face incidence check: in the OpenCV ChArUco pattern frame,
  // +Z points into the board, so front-facing views have positive dot product
  // with the camera-to-board ray `center_in_cam`.
  const double center_norm = center_in_cam.norm();
  if (!(center_norm > kMinDepthMeters)) {
    return std::nullopt;
  }
  const eigenmath::Vector3d board_z_in_cam =
      camera_t_board.rotationMatrix().col(2);
  const double cos_incidence = board_z_in_cam.dot(center_in_cam) / center_norm;
  if (!(cos_incidence > std::cos(DegToRad(options_.max_incidence_deg)))) {
    return std::nullopt;
  }
  const double incidence_deg =
      RadToDeg(std::acos(std::clamp(cos_incidence, -1.0, 1.0)));
  if (incidence_deg < options_.min_tilt_deg) {
    return std::nullopt;
  }

  // Project all corners plus the board center in a single OpenCV call.
  std::vector<eigenmath::Vector3d> query_points = board_corners_;
  query_points.push_back(scene_.board_center);
  auto projected = ProjectPoints(query_points, camera_t_board, camera_params);
  if (!projected.ok() || projected->size() != query_points.size()) {
    return std::nullopt;
  }

  const double image_width = static_cast<double>(image_dimensions.cols);
  const double image_height = static_cast<double>(image_dimensions.rows);
  const cv::Point2d& center_px = projected->back();
  if (!(center_px.x >= 0.0 && center_px.x <= image_width &&
        center_px.y >= 0.0 && center_px.y <= image_height)) {
    return std::nullopt;
  }

  const double margin = options_.image_margin_px;
  const eigenmath::Matrix3d rot = camera_t_board.rotationMatrix();
  const eigenmath::Vector3d trans = camera_t_board.translation();
  std::vector<eigenmath::Vector3d> visible;
  visible.reserve(board_corners_.size());
  for (size_t i = 0; i < board_corners_.size(); ++i) {
    if (!(rot.row(2).dot(board_corners_[i]) + trans.z() > kMinDepthMeters)) {
      continue;
    }
    const cv::Point2d& px = (*projected)[i];
    if (px.x >= margin && px.x <= image_width - margin && px.y >= margin &&
        px.y <= image_height - margin) {
      visible.push_back(board_corners_[i]);
    }
  }

  if (static_cast<int>(visible.size()) < min_corners_) {
    return std::nullopt;
  }
  return visible;
}

NextBestPoseParamVector NextBestPoseSamplerEngine::CanonicalizeParameters(
    NextBestPoseParamVector p) const {
  if (options_.max_tilt_deg == 0.0) {
    p[3] = 0.5;
    p[4] = 0.5;
  }
  if (options_.max_roll_deg == 0.0) {
    p[5] = 0.5;
  }
  return p;
}

NextBestPoseParamVector NextBestPoseSamplerEngine::SampleRandomParameters() {
  std::uniform_real_distribution<double> unit(0.0, 1.0);
  NextBestPoseParamVector p;
  for (int i = 0; i < kNumParams; ++i) {
    p[i] = unit(rng_);
  }
  return CanonicalizeParameters(p);
}

bool NextBestPoseSamplerEngine::IsNearExcluded(
    const NextBestPoseParamVector& p,
    absl::Span<const NextBestPoseParamVector> extra_excluded) const {
  const double sep = std::max(options_.rejected_exclusion_radius,
                              options_.min_candidate_separation);
  return IsWithinRadius(p, rejected_params_,
                        options_.rejected_exclusion_radius) ||
         IsWithinRadius(p, extra_excluded, sep);
}

std::optional<NextBestPoseParamVector>
NextBestPoseSamplerEngine::SampleAdmissibleRandomParameters(
    const CameraParams& camera_params,
    absl::Span<const NextBestPoseParamVector> extra_excluded) {
  for (int t = 0; t < options_.bootstrap_max_tries; ++t) {
    const NextBestPoseParamVector p = SampleRandomParameters();
    if (IsNearExcluded(p, extra_excluded)) {
      continue;
    }
    const Pose3d camera_t_board =
        scene_.CameraTBoard(BaseTAttachedFromParameters(p));
    if (VisibleObjectPointsIfAdmissible(camera_t_board, camera_params)
            .has_value()) {
      return p;
    }
  }
  return std::nullopt;
}

NextBestPoseCandidate NextBestPoseSamplerEngine::MakeCandidate(
    const NextBestPoseParamVector& p, std::optional<double> cost,
    bool is_bootstrap) const {
  const Pose3d base_t_attached = BaseTAttachedFromParameters(p);
  return NextBestPoseCandidate{
      .base_t_flange = scene_.BaseTFlange(base_t_attached),
      .cost = cost,
      .is_bootstrap = is_bootstrap,
  };
}

absl::StatusOr<std::vector<NextBestPoseCandidate>>
NextBestPoseSamplerEngine::SuggestBootstrapCandidates(
    const CameraParams& camera_params,
    const std::optional<NextBestPoseParamVector>& seed_params) {
  std::vector<NextBestPoseCandidate> candidates;
  candidates.reserve(options_.max_candidates);
  std::vector<NextBestPoseParamVector> chosen;
  chosen.reserve(options_.max_candidates);
  if (seed_params.has_value()) {
    const NextBestPoseParamVector canonical =
        CanonicalizeParameters(*seed_params);
    chosen.push_back(canonical);
    candidates.push_back(
        MakeCandidate(canonical, std::nullopt, /*is_bootstrap=*/true));
  }
  while (static_cast<int>(candidates.size()) < options_.max_candidates) {
    auto p = SampleAdmissibleRandomParameters(camera_params, chosen);
    if (!p.has_value()) {
      break;
    }
    chosen.push_back(*p);
    candidates.push_back(
        MakeCandidate(*p, std::nullopt, /*is_bootstrap=*/true));
  }
  if (candidates.empty()) {
    return absl::FailedPreconditionError(
        "Next-best-pose bootstrap failed to find any admissible pose within "
        "the "
        "configured sampling bounds and view constraints.");
  }
  return candidates;
}

struct NextBestPoseSamplerEngine::OptimizationContext {
  const NextBestPoseSamplerEngine* engine = nullptr;
  const CameraParams* camera_params = nullptr;
  const NextBestPoseObjective* objective = nullptr;
  const std::vector<NextBestPoseParamVector>* rejected_params = nullptr;
  double rejected_exclusion_radius = 0.0;
  std::vector<NextBestPoseSamplerEngine::EvaluatedCandidate>* candidates =
      nullptr;
};

double NextBestPoseSamplerEngine::IsresObjective(unsigned n, const double* x,
                                                 double* /*grad*/, void* data) {
  auto* ctx = static_cast<OptimizationContext*>(data);
  if (n != kNumParams || x == nullptr) {
    return kInfeasibleCost;
  }
  NextBestPoseParamVector params;
  for (int i = 0; i < kNumParams; ++i) {
    if (!std::isfinite(x[i])) {
      return kInfeasibleCost;
    }
    params[i] = x[i];
  }
  params = ctx->engine->CanonicalizeParameters(params);
  if (IsWithinRadius(params, *ctx->rejected_params,
                     ctx->rejected_exclusion_radius)) {
    return kInfeasibleCost;
  }

  const Pose3d base_t_attached =
      ctx->engine->BaseTAttachedFromParameters(params);
  const Pose3d camera_t_board =
      ctx->engine->scene().CameraTBoard(base_t_attached);
  auto visible_points = ctx->engine->VisibleObjectPointsIfAdmissible(
      camera_t_board, *ctx->camera_params);
  if (!visible_points.has_value()) {
    return kInfeasibleCost;
  }

  const Pose3d base_t_flange =
      ctx->engine->scene().BaseTFlange(base_t_attached);
  const std::optional<double> cost =
      ctx->objective->Evaluate(base_t_flange, camera_t_board, *visible_points);
  if (!cost.has_value() || !std::isfinite(*cost)) {
    return kInfeasibleCost;
  }
  ctx->candidates->push_back(
      EvaluatedCandidate{.cost = *cost, .parameters = params});
  return *cost;
}

absl::StatusOr<std::vector<NextBestPoseSamplerEngine::EvaluatedCandidate>>
NextBestPoseSamplerEngine::RunIsresOptimization(
    const CameraParams& camera_params, const NextBestPoseObjective& objective,
    const std::optional<NextBestPoseParamVector>& start_params) {
  std::array<double, kNumParams> lower_bounds = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
  std::array<double, kNumParams> upper_bounds = {1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
  if (options_.max_tilt_deg == 0.0) {
    lower_bounds[3] = upper_bounds[3] = 0.5;
    lower_bounds[4] = upper_bounds[4] = 0.5;
  }
  if (options_.max_roll_deg == 0.0) {
    lower_bounds[5] = upper_bounds[5] = 0.5;
  }

  std::array<double, kNumParams> xopt = {0.5, 0.5, 0.5, 0.5, 0.5, 0.5};
  if (start_params.has_value()) {
    const NextBestPoseParamVector start = CanonicalizeParameters(*start_params);
    for (int i = 0; i < kNumParams; ++i) {
      xopt[i] = std::clamp(start[i], lower_bounds[i], upper_bounds[i]);
    }
  }

  std::vector<EvaluatedCandidate> evaluated;
  evaluated.reserve(options_.max_evaluations);
  OptimizationContext ctx{
      .engine = this,
      .camera_params = &camera_params,
      .objective = &objective,
      .rejected_params = &rejected_params_,
      .rejected_exclusion_radius = options_.rejected_exclusion_radius,
      .candidates = &evaluated,
  };

  std::uniform_int_distribution<uint32_t> seed_dist(
      1, static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
  const unsigned long nlopt_seed = seed_dist(rng_);

  // NLopt builds its MT19937 PRNG state with `THREADLOCAL=__thread`, so
  // `nlopt_srand` is thread-local and concurrent calls do not interfere.
  nlopt_srand(nlopt_seed);
  NloptUniquePtr opt(nlopt_create(NLOPT_GN_ISRES, kNumParams));
  if (opt == nullptr) {
    return absl::InternalError("Failed to create NLopt ISRES optimizer.");
  }
  INTR_RETURN_IF_ERROR(
      CheckNloptResult(nlopt_set_lower_bounds(opt.get(), lower_bounds.data()),
                       "nlopt_set_lower_bounds", opt.get()));
  INTR_RETURN_IF_ERROR(
      CheckNloptResult(nlopt_set_upper_bounds(opt.get(), upper_bounds.data()),
                       "nlopt_set_upper_bounds", opt.get()));
  INTR_RETURN_IF_ERROR(
      CheckNloptResult(nlopt_set_maxeval(opt.get(), options_.max_evaluations),
                       "nlopt_set_maxeval", opt.get()));
  if (options_.ftol_abs > 0.0) {
    INTR_RETURN_IF_ERROR(
        CheckNloptResult(nlopt_set_ftol_abs(opt.get(), options_.ftol_abs),
                         "nlopt_set_ftol_abs", opt.get()));
  }
  INTR_RETURN_IF_ERROR(
      CheckNloptResult(nlopt_set_min_objective(opt.get(), IsresObjective, &ctx),
                       "nlopt_set_min_objective", opt.get()));
  double best_cost = kInfeasibleCost;
  const nlopt_result opt_result =
      nlopt_optimize(opt.get(), xopt.data(), &best_cost);
  if (opt_result < 0) {
    return CheckNloptResult(opt_result, "nlopt_optimize", opt.get());
  }
  return evaluated;
}

std::vector<NextBestPoseCandidate>
NextBestPoseSamplerEngine::SelectDiverseCandidates(
    std::vector<EvaluatedCandidate>& evaluated) const {
  std::ranges::sort(
      evaluated, [](const EvaluatedCandidate& a, const EvaluatedCandidate& b) {
        return a.cost < b.cost;
      });

  const double min_sep = std::max(options_.rejected_exclusion_radius,
                                  options_.min_candidate_separation);
  std::vector<NextBestPoseCandidate> candidates;
  candidates.reserve(options_.max_candidates);
  std::vector<NextBestPoseParamVector> selected_params;
  selected_params.reserve(options_.max_candidates);
  for (const auto& [cost, params] : evaluated) {
    if (static_cast<int>(candidates.size()) >= options_.max_candidates) {
      break;
    }
    if (IsWithinRadius(params, selected_params, min_sep)) {
      continue;
    }
    selected_params.push_back(params);
    candidates.push_back(MakeCandidate(params, cost, /*is_bootstrap=*/false));
  }
  if (candidates.empty() && !evaluated.empty()) {
    const auto& [cost, params] = evaluated.front();
    candidates.push_back(MakeCandidate(params, cost, /*is_bootstrap=*/false));
  }
  return candidates;
}

absl::StatusOr<std::vector<NextBestPoseCandidate>>
NextBestPoseSamplerEngine::SuggestCandidates(
    const CameraParams& camera_params, const NextBestPoseObjective& objective,
    int num_committed_views, NextBestPoseSamplingMode mode) {
  const Dimensions& dims = camera_params.Dimensions();
  if (dims.cols <= 0 || dims.rows <= 0) {
    return absl::InvalidArgumentError(
        "Next-best-pose sampler requires positive camera image dimensions.");
  }
  if (mode == NextBestPoseSamplingMode::kForceRandom ||
      num_committed_views < options_.num_bootstrap_poses ||
      !objective.ReadyForOptimization()) {
    return SuggestBootstrapCandidates(camera_params);
  }

  const std::optional<NextBestPoseParamVector> start_params =
      SampleAdmissibleRandomParameters(camera_params);
  INTR_ASSIGN_OR_RETURN(
      std::vector<EvaluatedCandidate> evaluated,
      RunIsresOptimization(camera_params, objective, start_params));
  if (evaluated.empty()) {
    LOG(WARNING)
        << "Next-best-pose ISRES found no admissible pose; falling back to "
           "random admissible shortlist.";
    return SuggestBootstrapCandidates(camera_params, start_params);
  }

  return SelectDiverseCandidates(evaluated);
}

void NextBestPoseSamplerEngine::RecordRejected(
    const NextBestPoseParamVector& parameters) {
  rejected_params_.push_back(CanonicalizeParameters(parameters));
}

void NextBestPoseSamplerEngine::RecordRejectedPose(
    const Pose3d& base_t_flange) {
  const NextBestPoseParamVector params =
      ParametersFromBaseTFlange(base_t_flange);
  if (params.allFinite()) {
    RecordRejected(params);
  }
}

}  // namespace intrinsic::perception::internal
