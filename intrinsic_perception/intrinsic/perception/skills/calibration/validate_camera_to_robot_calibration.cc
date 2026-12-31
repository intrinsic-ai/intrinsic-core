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

#include "intrinsic/perception/skills/calibration/validate_camera_to_robot_calibration.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/str_join.h"
#include "google/protobuf/message.h"
#include "grpcpp/client_context.h"
#include "intrinsic/assets/dependencies/utils.h"
#include "intrinsic/perception/proto/v1/calibration_service.grpc.pb.h"
#include "intrinsic/perception/proto/v1/calibration_service.pb.h"
#include "intrinsic/perception/proto/v1/camera_setup.pb.h"
#include "intrinsic/perception/skills/calibration/validate_camera_to_robot_calibration.pb.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace skills {

using intrinsic_proto::perception::v1::CAMERA_SETUP_UNSPECIFIED;

std::unique_ptr<SkillInterface>
ValidateCameraToRobotCalibration::CreateSkill() {
  return std::make_unique<ValidateCameraToRobotCalibration>();
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>>
ValidateCameraToRobotCalibration::Execute(const ExecuteRequest& request,
                                          ExecuteContext& context) {
  INTR_ASSIGN_OR_RETURN(
      auto params,
      request.params<
          intrinsic_proto::skills::ValidateCameraToRobotCalibrationParams>());

  // Set up connection to calibration service.
  INTR_ASSIGN_OR_RETURN(
      std::shared_ptr<grpc::Channel> channel,
      intrinsic::assets::dependencies::Connect(
          params.calibration_service(),
          "grpc://intrinsic_proto.perception.v1.CalibrationService"));
  auto calibration_service_stub =
      intrinsic_proto::perception::v1::CalibrationService::NewStub(channel);
  if (calibration_service_stub == nullptr) {
    return absl::FailedPreconditionError(
        "Calibration service stub could not be created.");
  }
  grpc::ClientContext validate_context;
  validate_context.set_deadline(std::chrono::system_clock::now() +
                                std::chrono::seconds(600));

  intrinsic_proto::perception::v1::ValidateRequest validate_request;
  validate_request.set_validate_camera_to_robot(true);

  if (params.calibration_type() == CAMERA_SETUP_UNSPECIFIED) {
    return absl::InvalidArgumentError("Invalid CameraSetup.");
  }

  validate_request.set_camera_to_robot_calibration_type(
      params.calibration_type());

  intrinsic_proto::perception::v1::ValidationResult validation_response;
  INTR_RETURN_IF_ERROR(ToAbslStatus(calibration_service_stub->Validate(
      &validate_context, validate_request, &validation_response)));

  if (validation_response.camera_to_robot_validation_results().empty()) {
    return absl::InternalError(
        "Camera-to-robot validation failed to produce any results.");
  }

  double max_trans_rmse = 0.0;
  double max_trans_max = 0.0;
  double max_rot_rmse = 0.0;
  double max_rot_max = 0.0;

  std::vector<std::string> failed_translation_cameras;
  std::vector<std::string> failed_rotation_cameras;

  int camera_idx = 0;
  for (const auto& result :
       validation_response.camera_to_robot_validation_results()) {
    // Fall back to the position at which the camera was passed to
    // `initialize_calibration` if the calibration service does not report the
    // camera name.
    const std::string camera_label =
        result.camera_name().empty()
            ? absl::StrCat("Camera with index ", camera_idx)
            : result.camera_name();

    max_trans_rmse =
        std::max(max_trans_rmse, result.translation_root_mean_square_error());
    max_trans_max = std::max(max_trans_max, result.translation_maximum_error());
    max_rot_rmse = std::max(
        max_rot_rmse, result.rotation_root_mean_square_error_in_degrees());
    max_rot_max =
        std::max(max_rot_max, result.rotation_maximum_error_in_degrees());

    if (params.has_translation_maximum_error_threshold() &&
        result.translation_maximum_error() >
            params.translation_maximum_error_threshold()) {
      failed_translation_cameras.push_back(
          absl::StrFormat("%s (%.5f m > %.5f m)", camera_label,
                          result.translation_maximum_error(),
                          params.translation_maximum_error_threshold()));
    }
    if (params.has_rotation_maximum_error_threshold_in_degrees() &&
        result.rotation_maximum_error_in_degrees() >
            params.rotation_maximum_error_threshold_in_degrees()) {
      failed_rotation_cameras.push_back(absl::StrFormat(
          "%s (%.4f deg > %.4f deg)", camera_label,
          result.rotation_maximum_error_in_degrees(),
          params.rotation_maximum_error_threshold_in_degrees()));
    }
    camera_idx++;
  }

  LOG(INFO) << "Camera-to-robot validation max translation RMSE: "
            << max_trans_rmse
            << "\nCamera-to-robot validation max translation MAX: "
            << max_trans_max
            << "\nCamera-to-robot validation max rotation RMSE: "
            << max_rot_rmse
            << "\nCamera-to-robot validation max rotation MAX: " << max_rot_max;

  if (!failed_translation_cameras.empty() || !failed_rotation_cameras.empty()) {
    std::string error_message =
        "Camera-to-robot calibration error is too high:";
    if (!failed_translation_cameras.empty()) {
      absl::StrAppend(&error_message, " Cameras [",
                      absl::StrJoin(failed_translation_cameras, ", "),
                      "] failed translation threshold.");
    }
    if (!failed_rotation_cameras.empty()) {
      absl::StrAppend(&error_message, " Cameras [",
                      absl::StrJoin(failed_rotation_cameras, ", "),
                      "] failed rotation threshold.");
    }
    absl::StrAppend(
        &error_message,
        " The dataset might contain outliers or not enough poses to provide a "
        "good calibration. Please collect a new dataset for calibration.");
    return absl::FailedPreconditionError(error_message);
  }

  auto result = std::make_unique<
      intrinsic_proto::skills::ValidateCameraToRobotCalibrationResult>();
  result->set_translation_root_mean_square_error(max_trans_rmse);
  result->set_translation_maximum_error(max_trans_max);
  result->set_rotation_root_mean_square_error_in_degrees(max_rot_rmse);
  result->set_rotation_maximum_error_in_degrees(max_rot_max);
  *result->mutable_per_camera_results() =
      validation_response.camera_to_robot_validation_results();

  return result;
}

absl::StatusOr<std::unique_ptr<::google::protobuf::Message>>
ValidateCameraToRobotCalibration::Preview(const PreviewRequest& request,
                                          PreviewContext& context) {
  return std::make_unique<
      intrinsic_proto::skills::ValidateCameraToRobotCalibrationResult>();
}

absl::StatusOr<intrinsic_proto::skills::Footprint>
ValidateCameraToRobotCalibration::GetFootprint(
    const GetFootprintRequest& request, GetFootprintContext& context) const {
  return intrinsic_proto::skills::Footprint();
}

}  // namespace skills
}  // namespace intrinsic
