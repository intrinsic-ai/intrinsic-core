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

#include "intrinsic/perception/cameras/sensor_image.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

#include "absl/log/check.h"
#include "absl/time/time.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/perception/core/camera_params.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"

namespace intrinsic {
namespace perception {

SensorImage::SensorImage(int64_t sensor_id, absl::Time acquisition_time,
                         std::optional<CameraParams> camera_params,
                         std::optional<Pose> camera_t_sensor,
                         ImageVariant&& image)
    : sensor_id_(sensor_id),
      acquisition_time_(acquisition_time),
      camera_params_(std::move(camera_params)),
      camera_t_sensor_(std::move(camera_t_sensor)),
      image_(std::move(image)) {}

SensorImage::SensorImage(SensorImage&& image, const Pose& camera_t_sensor)
    : sensor_id_(image.sensor_id()),
      acquisition_time_(std::move(image.acquisition_time_)),
      camera_params_(std::move(image.camera_params_)),
      camera_t_sensor_(camera_t_sensor),
      image_(std::move(image.image_)) {}

SensorImage::SensorImage(const SensorImage& image, ImageVariant&& image_variant)
    : SensorImage(image.sensor_id(), image.acquisition_time(),
                  image.camera_params(), image.camera_t_sensor(),
                  std::move(image_variant)) {}

int64_t SensorImage::sensor_id() const { return sensor_id_; }

const absl::Time& SensorImage::acquisition_time() const {
  return acquisition_time_;
}

const std::optional<Pose3d>& SensorImage::camera_t_sensor() const {
  return camera_t_sensor_;
}

const std::optional<CameraParams>& SensorImage::camera_params() const {
  return camera_params_;
}

Dimensions SensorImage::Dimensions() const {
  return std::visit([](const auto& img) { return img.dimensions(); }, image_);
}

SensorImageBuilder::SensorImageBuilder()
    : image_(SensorImage(0, absl::InfinitePast(), std::nullopt, std::nullopt,
                         Image<Rgb8u>(Dimensions(0, 0)))) {}

SensorImageBuilder& SensorImageBuilder::From(SensorImage&& image) {
  image_ = std::move(image);
  return *this;
}

SensorImageBuilder& SensorImageBuilder::SetSensorId(int64_t sensor_id) {
  image_.sensor_id_ = sensor_id;
  return *this;
}

SensorImageBuilder& SensorImageBuilder::SetAcquisitionTime(
    absl::Time acquisition_time) {
  image_.acquisition_time_ = acquisition_time;
  return *this;
}

SensorImageBuilder& SensorImageBuilder::SetCameraParams(
    std::optional<CameraParams> camera_params) {
  image_.camera_params_ = std::move(camera_params);
  return *this;
}

SensorImageBuilder& SensorImageBuilder::SetCameraTSensor(
    std::optional<Pose> camera_t_sensor) {
  image_.camera_t_sensor_ = std::move(camera_t_sensor);
  return *this;
}

SensorImageBuilder& SensorImageBuilder::SetImage(
    SensorImage::ImageVariant&& image) {
  image_.image_ = std::move(image);
  return *this;
}

SensorImage SensorImageBuilder::Build() {
  CHECK(!is_built_) << "SensorImageBuilder can only be built once.";
  is_built_ = true;
  return std::move(image_);
}

}  // namespace perception
}  // namespace intrinsic
