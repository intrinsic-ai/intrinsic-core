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

#include "intrinsic/perception/core/undistortion.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/distortion_params.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"
#include "intrinsic/perception/core/intrinsic_params.h"
#include "intrinsic/perception/core/opencv_wrapper.h"
#include "intrinsic/util/status/ret_check.h"
#include "intrinsic/util/status/status_macros.h"
#include "opencv2/core/base.hpp"
#include "opencv2/core/hal/interface.h"
#include "opencv2/core/mat.hpp"
#include "opencv2/core/types.hpp"
#include "opencv2/imgproc.hpp"

namespace intrinsic {
namespace perception {

namespace {

absl::Status ValidateCameraParamsForUndistortion(
    const CameraParams& camera_params) {
  const IntrinsicParams& intrinsics = camera_params.intrinsic_params;
  if (intrinsics.dimensions().cols <= 0 || intrinsics.dimensions().rows <= 0) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Camera dimensions must be positive, got ",
        intrinsics.dimensions().cols, " x ", intrinsics.dimensions().rows));
  }
  // OpenCV's cv::remap asserts that width and height are strictly less than
  // SHRT_MAX (32767):
  // https://github.com/opencv/opencv/blob/5.1.0/modules/imgproc/src/imgwarp.cpp#L1454
  if (intrinsics.dimensions().cols >= std::numeric_limits<int16_t>::max() ||
      intrinsics.dimensions().rows >= std::numeric_limits<int16_t>::max()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Camera dimensions must be less than ",
        std::numeric_limits<int16_t>::max(), ", got ",
        intrinsics.dimensions().cols, " x ", intrinsics.dimensions().rows));
  }
  const int64_t area = static_cast<int64_t>(intrinsics.dimensions().cols) *
                       intrinsics.dimensions().rows;
  if (area > std::numeric_limits<int32_t>::max() /
                 static_cast<int64_t>(sizeof(Generic32f2::PixelType))) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Camera dimensions overflow maximum supported map size: ",
        intrinsics.dimensions().cols, " x ", intrinsics.dimensions().rows));
  }
  const double fx = intrinsics.focal_length_x();
  const double fy = intrinsics.focal_length_y();
  if (!std::isfinite(fx) || !std::isfinite(fy) || fx <= 0.0 || fy <= 0.0) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Focal lengths must be positive and finite, got fx=", fx, ", fy=", fy));
  }
  const double det = fx * fy;
  if (!std::isfinite(det) || !std::isfinite(1.0 / det) ||
      !std::isfinite(1.0 / fx) || !std::isfinite(1.0 / fy)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Focal lengths must yield a finite, invertible intrinsic matrix, got "
        "fx=",
        fx, ", fy=", fy));
  }
  const double cx = intrinsics.principal_point_x();
  const double cy = intrinsics.principal_point_y();
  if (!std::isfinite(cx) || !std::isfinite(cy)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Principal point must be finite, got cx=", cx, ", cy=", cy));
  }
  if (camera_params.distortion_params.has_value()) {
    const DistortionParams& dp = *camera_params.distortion_params;
    const std::array<double, 14> coeffs = {dp.k1, dp.k2, dp.p1, dp.p2, dp.k3,
                                           dp.k4, dp.k5, dp.k6, dp.s1, dp.s2,
                                           dp.s3, dp.s4, dp.tx, dp.ty};
    if (absl::c_any_of(coeffs, [](double c) { return !std::isfinite(c); })) {
      return absl::InvalidArgumentError(
          "Distortion coefficients must be finite.");
    }
  }
  return absl::OkStatus();
}

template <typename TImageType>
absl::StatusOr<std::decay_t<TImageType>> undistorted(
    TImageType&& distorted_image,
    const std::optional<CameraParams>& camera_params,
    const Image<Generic16i2>& undist_map_xy,
    const Image<Generic16u>& undist_interp_tables,
    int interpolation_type = cv::INTER_LINEAR) {
  using ImageType = std::decay_t<TImageType>;

  if (camera_params.has_value() &&
      distorted_image.dimensions() != camera_params->Dimensions()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Distorted image dimensions ", distorted_image.dimensions().cols, " x ",
        distorted_image.dimensions().rows,
        " do not match undistortion camera params dimensions ",
        camera_params->Dimensions().cols, " x ",
        camera_params->Dimensions().rows));
  }
  if (undist_map_xy.empty() || undist_interp_tables.empty()) {
    return std::forward<TImageType>(distorted_image);
  }
  if (distorted_image.dimensions() != undist_map_xy.dimensions()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "Distorted image dimensions ", distorted_image.dimensions().cols, " x ",
        distorted_image.dimensions().rows,
        " do not match undistortion map dimensions ",
        undist_map_xy.dimensions().cols, " x ",
        undist_map_xy.dimensions().rows));
  }

  ImageType undistorted_image{distorted_image.dimensions()};

  const cv::Mat cv_distorted_image = UnsafeConstCastCvMat(distorted_image);
  cv::Mat cv_undistorted_image = ToCvMat(undistorted_image);

  const cv::Mat cv_map_xy = UnsafeConstCastCvMat(undist_map_xy);
  const cv::Mat cv_interp_tables = UnsafeConstCastCvMat(undist_interp_tables);

  INTR_RETURN_IF_ERROR(TryCatchCvFunction(
      [&]() {
        cv::remap(cv_distorted_image, cv_undistorted_image, cv_map_xy,
                  cv_interp_tables, interpolation_type, cv::BORDER_CONSTANT,
                  cv::Scalar{});
      },
      absl::StatusCode::kInvalidArgument));

  return undistorted_image;
}

}  // namespace

absl::StatusOr<Undistortion> Undistortion::Create(
    const CameraParams& camera_params) {
  INTR_RETURN_IF_ERROR(ValidateCameraParamsForUndistortion(camera_params));
  if (!camera_params.distortion_params.has_value()) {
    return Undistortion(camera_params);
  }
  const DistortionParams& distortion_params =
      camera_params.distortion_params.value();
  if (DistortionParamsNear(distortion_params, DistortionParams(), 0.0).ok()) {
    return Undistortion(camera_params);
  }

  const IntrinsicParams& intrinsics = camera_params.intrinsic_params;
  const cv::Mat intrinsic_matrix = ToCvIntrinsicParams(intrinsics);
  const cv::Mat distortion_coeffs = ToCvDistortionParams(distortion_params);
  const cv::Size2i image_size{intrinsics.dimensions().cols,
                              intrinsics.dimensions().rows};

  cv::Mat cv_map_xy;
  cv::Mat cv_interp_tables;

  INTR_RETURN_IF_ERROR(TryCatchCvFunction(
      [&]() {
        cv::initUndistortRectifyMap(intrinsic_matrix, distortion_coeffs,
                                    cv::Mat(), intrinsic_matrix, image_size,
                                    CV_16SC2, cv_map_xy, cv_interp_tables);
      },
      absl::StatusCode::kInvalidArgument));

  return Undistortion(camera_params,
                      MoveToImage<Generic16i2>(std::move(cv_map_xy)),
                      MoveToImage<Generic16u>(std::move(cv_interp_tables)));
}

const std::optional<CameraParams>& Undistortion::camera_params() const {
  return camera_params_;
}

template <>
absl::StatusOr<Image<Rgb8u>> Undistortion::operator()(
    const Image<Rgb8u>& distorted_image) const {
  return undistorted(distorted_image, camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Gray8u>> Undistortion::operator()(
    const Image<Gray8u>& distorted_image) const {
  return undistorted(distorted_image, camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Gray32f>> Undistortion::operator()(
    const Image<Gray32f>& distorted_image) const {
  return undistorted(distorted_image, camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Depth32f>> Undistortion::operator()(
    const Image<Depth32f>& distorted_image) const {
  return undistorted(distorted_image, camera_params_, undist_map_xy_,
                     undist_interp_tables_, cv::INTER_NEAREST);
}

template <>
absl::StatusOr<Image<Rgb8u>> Undistortion::operator()(
    Image<Rgb8u>&& distorted_image) const {
  return undistorted(std::move(distorted_image), camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Gray8u>> Undistortion::operator()(
    Image<Gray8u>&& distorted_image) const {
  return undistorted(std::move(distorted_image), camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Gray32f>> Undistortion::operator()(
    Image<Gray32f>&& distorted_image) const {
  return undistorted(std::move(distorted_image), camera_params_, undist_map_xy_,
                     undist_interp_tables_);
}

template <>
absl::StatusOr<Image<Depth32f>> Undistortion::operator()(
    Image<Depth32f>&& distorted_image) const {
  return undistorted(std::move(distorted_image), camera_params_, undist_map_xy_,
                     undist_interp_tables_, cv::INTER_NEAREST);
}

absl::StatusOr<Image<Generic32f2>> CreateUndistortionMap(
    const CameraParams& camera_params) {
  INTR_RET_CHECK(camera_params.distortion_params.has_value());
  INTR_RETURN_IF_ERROR(ValidateCameraParamsForUndistortion(camera_params));

  const IntrinsicParams& intrinsics = camera_params.intrinsic_params;
  const cv::Mat intrinsic_matrix = ToCvIntrinsicParams(intrinsics);
  const cv::Mat distortion_coeffs =
      ToCvDistortionParams(camera_params.distortion_params.value());
  const cv::Size2i image_size{intrinsics.dimensions().cols,
                              intrinsics.dimensions().rows};

  cv::Mat cv_map_xy;
  cv::Mat unused;
  INTR_RETURN_IF_ERROR(TryCatchCvFunction(
      [&]() {
        cv::initUndistortRectifyMap(intrinsic_matrix, distortion_coeffs,
                                    cv::Mat(), intrinsic_matrix, image_size,
                                    CV_32FC2, cv_map_xy, unused);
      },
      absl::StatusCode::kInvalidArgument));

  return MoveToImage<Generic32f2>(std::move(cv_map_xy));
}

}  // namespace perception
}  // namespace intrinsic
