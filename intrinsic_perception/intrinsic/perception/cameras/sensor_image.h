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

#ifndef INTRINSIC_PERCEPTION_PUBLIC_SENSOR_IMAGE_H_
#define INTRINSIC_PERCEPTION_PUBLIC_SENSOR_IMAGE_H_

#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "absl/base/attributes.h"
#include "absl/base/nullability.h"
#include "absl/time/time.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"

namespace intrinsic {
namespace perception {
namespace internal {

template <typename T, typename Variant>
inline constexpr bool kIsVariantAlternative = false;

template <typename T, typename... Ts>
inline constexpr bool kIsVariantAlternative<T, std::variant<Ts...>> =
    (std::is_same_v<T, Ts> || ...);

}  // namespace internal

// Lightweight per-sensor metadata associated with a `SensorImage` (the
// non-image fields of a `v1::SensorImage` proto).
struct SensorMetadata {
  int64_t sensor_id = 0;
  absl::Time acquisition_time;
  std::optional<CameraParams> camera_params;
  std::optional<Pose> camera_t_sensor;
};

// Data class associated with SensorImage protobuf.
// Contains an image from a single sensor on a multiframe camera.
class SensorImage {
 public:
  // Single source of truth for supported image types.
  using ImageVariant =
      std::variant<Image<Rgb8u>, Image<Gray8u>, Image<Gray32f>, Image<Depth32f>,
                   Image<Point32f>, Image<Normal32f>>;

  template <typename Traits>
  static constexpr bool kSupportsTrait =
      internal::kIsVariantAlternative<Image<Traits>, ImageVariant>;

  SensorImage() = delete;

  // Constructor from a specific image.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  SensorImage(int64_t sensor_id, absl::Time acquisition_time,
              std::optional<CameraParams> camera_params,
              std::optional<Pose> camera_t_sensor, Image<Traits>&& buffer);

  // Constructor from an ImageVariant rvalue.
  SensorImage(int64_t sensor_id, absl::Time acquisition_time,
              std::optional<CameraParams> camera_params,
              std::optional<Pose> camera_t_sensor, ImageVariant&& image);

  // Prevent silent deep copies from lvalue Image<Traits> via implicit
  // conversion to ImageVariant&&.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  SensorImage(int64_t, absl::Time, std::optional<CameraParams>,
              std::optional<Pose>, const Image<Traits>&) = delete;

  // Special constructor with new pose.
  SensorImage(SensorImage&& image, const Pose& camera_t_sensor);

  // Special constructor with new image.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  SensorImage(const SensorImage& image, Image<Traits>&& buffer);

  SensorImage(const SensorImage& image, ImageVariant&& image_variant);

  template <typename Traits>
    requires kSupportsTrait<Traits>
  SensorImage(const SensorImage&, const Image<Traits>&) = delete;

  const SensorMetadata& metadata() const;
  int64_t sensor_id() const;
  const absl::Time& acquisition_time() const;
  const std::optional<Pose>& camera_t_sensor() const;

  const std::optional<CameraParams>& camera_params() const;

  [[nodiscard]] const ImageVariant& image()
      const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return image_;
  }
  [[nodiscard]] ImageVariant&& image() && ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return std::move(image_);
  }

  // Returns true if this SensorImage currently holds an image of type `Traits`.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  [[nodiscard]] bool Holds() const {
    return std::holds_alternative<Image<Traits>>(image_);
  }

  // Returns a pointer to the stored image if it has type `Traits`, or nullptr
  // otherwise. The returned pointer must not outlive this SensorImage.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  [[nodiscard]] const Image<Traits>* absl_nullable GetIf()
      const& ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return std::get_if<Image<Traits>>(&image_);
  }

  // Forbid taking a pointer into a temporary SensorImage.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  const Image<Traits>* absl_nullable GetIf() const&& = delete;

  // Moves out and returns the stored image if it has type `Traits` (leaving an
  // empty `Image<Traits>` inside this SensorImage), or returns `std::nullopt`
  // without modifying the image on type mismatch.
  template <typename Traits>
    requires kSupportsTrait<Traits>
  [[nodiscard]] std::optional<Image<Traits>> Take() && {
    if (auto* img = std::get_if<Image<Traits>>(&image_)) {
      return std::move(*img);
    }
    return std::nullopt;
  }

  Dimensions Dimensions() const;

 private:
  SensorMetadata metadata_;
  ImageVariant image_;

  friend class SensorImageBuilder;
};

// Template definitions.

template <typename Traits>
  requires SensorImage::kSupportsTrait<Traits>
SensorImage::SensorImage(int64_t sensor_id, absl::Time acquisition_time,
                         std::optional<CameraParams> camera_params,
                         std::optional<Pose> camera_t_sensor,
                         Image<Traits>&& buffer)
    : metadata_{.sensor_id = sensor_id,
                .acquisition_time = acquisition_time,
                .camera_params = std::move(camera_params),
                .camera_t_sensor = std::move(camera_t_sensor)},
      image_(std::move(buffer)) {}

template <typename Traits>
  requires SensorImage::kSupportsTrait<Traits>
SensorImage::SensorImage(const SensorImage& image, Image<Traits>&& buffer)
    : SensorImage(image.sensor_id(), image.acquisition_time(),
                  image.camera_params(), image.camera_t_sensor(),
                  std::move(buffer)) {}

// Builder class for SensorImage.
//
// Example usage:
//   SensorImage sensor_image = SensorImageBuilder()
//                                 .From(std::move(source_sensor_image))
//                                 .SetSensorId(123)
//                                 .SetCameraParams(camera_params)
//                                 .Build();
class SensorImageBuilder {
 public:
  SensorImageBuilder();
  SensorImageBuilder& From(SensorImage&& image);

  SensorImageBuilder(SensorImageBuilder&& builder) = default;
  SensorImageBuilder& operator=(SensorImageBuilder&& builder) = default;
  SensorImageBuilder(const SensorImageBuilder&) = delete;
  SensorImageBuilder& operator=(const SensorImageBuilder&) = delete;

  SensorImageBuilder& SetSensorId(int64_t sensor_id);
  SensorImageBuilder& SetAcquisitionTime(absl::Time acquisition_time);
  SensorImageBuilder& SetCameraParams(
      std::optional<CameraParams> camera_params);
  SensorImageBuilder& SetCameraTSensor(std::optional<Pose> camera_t_sensor);

  template <typename Traits>
    requires SensorImage::kSupportsTrait<Traits>
  SensorImageBuilder& SetImage(Image<Traits>&& image) {
    image_.image_ = std::move(image);
    return *this;
  }

  SensorImageBuilder& SetImage(SensorImage::ImageVariant&& image);

  template <typename Traits>
    requires SensorImage::kSupportsTrait<Traits>
  SensorImageBuilder& SetImage(const Image<Traits>&) = delete;

  SensorImage Build();

 private:
  SensorImage image_;
  bool is_built_ = false;
};

}  // namespace perception
}  // namespace intrinsic

#endif  // INTRINSIC_PERCEPTION_PUBLIC_SENSOR_IMAGE_H_
