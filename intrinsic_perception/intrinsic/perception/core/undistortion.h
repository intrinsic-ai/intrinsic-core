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

#ifndef INTRINSIC_PERCEPTION_CORE_UNDISTORTION_H_
#define INTRINSIC_PERCEPTION_CORE_UNDISTORTION_H_

#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"

namespace intrinsic {
namespace perception {

// This class can be used to undistort images. It is implemented as a class
// since it caches the maps required for the undistortion to improve the
// performance.
class Undistortion {
 public:
  template <typename ImageTrait>
  static constexpr bool kSupportsTrait =
      std::is_same_v<ImageTrait, Rgb8u> || std::is_same_v<ImageTrait, Gray8u> ||
      std::is_same_v<ImageTrait, Gray32f> ||
      std::is_same_v<ImageTrait, Depth32f>;

  Undistortion() = default;

  // Creates an Undistortion instance for the given camera parameters.
  // Returns InvalidArgumentError if the dimensions are non-positive or exceed
  // OpenCV remap/map limits, focal lengths are non-positive or non-finite,
  // principal point or distortion coefficients are non-finite, or OpenCV map
  // initialization fails.
  static absl::StatusOr<Undistortion> Create(const CameraParams& camera_params);

  // Returns the internally used camera params, if set.
  const std::optional<CameraParams>& camera_params() const;

  // This function returns undistorted images and makes the class behave like a
  // function. It can be used as
  // <pre>
  //   INTR_ASSIGN_OR_RETURN(Undistortion undistort,
  //                         Undistortion::Create(camera_params));
  //   INTR_ASSIGN_OR_RETURN(const Image<Rgb8u> undistorted_image,
  //                         undistort(distorted_image));
  // </pre>
  //
  // Returns InvalidArgumentError if `distorted_image.dimensions()` does not
  // match the camera parameters dimensions or if OpenCV remapping fails.
  // If no undistortion is required, this function call will result in a copy of
  // the input image.
  template <typename ImageTrait>
    requires kSupportsTrait<ImageTrait>
  absl::StatusOr<Image<ImageTrait>> operator()(
      const Image<ImageTrait>& distorted_image) const;

  // Returns undistorted images, or InvalidArgumentError if
  // `distorted_image.dimensions()` does not match the camera parameters
  // dimensions or if OpenCV remapping fails.
  // If no undistortion is required, this function returns the input image as is
  // and will trigger no unnecessary copy of the input image.
  template <typename ImageTrait>
    requires kSupportsTrait<ImageTrait>
  absl::StatusOr<Image<ImageTrait>> operator()(
      Image<ImageTrait>&& distorted_image) const;

 private:
  explicit Undistortion(const CameraParams& camera_params,
                        Image<Generic16i2> undist_map_xy = {},
                        Image<Generic16u> undist_interp_tables = {})
      : camera_params_(camera_params),
        undist_map_xy_(std::move(undist_map_xy)),
        undist_interp_tables_(std::move(undist_interp_tables)) {}

  std::optional<CameraParams> camera_params_;
  Image<Generic16i2> undist_map_xy_;
  Image<Generic16u> undist_interp_tables_;
};

// A map from sensor id to undistortion.
using UndistortionBySensorId = absl::flat_hash_map<int64_t, Undistortion>;

// Creates an undistortion map with float coordinates for given camera params.
absl::StatusOr<Image<Generic32f2>> CreateUndistortionMap(
    const CameraParams& camera_params);

}  // namespace perception
}  // namespace intrinsic

#endif  // INTRINSIC_PERCEPTION_CORE_UNDISTORTION_H_
