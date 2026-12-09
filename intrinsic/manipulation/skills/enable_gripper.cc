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

#include "intrinsic/manipulation/skills/enable_gripper.h"

#include <cstdint>
#include <memory>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "google/protobuf/message.h"
#include "grpcpp/client_context.h"
#include "grpcpp/support/status.h"
#include "grpcpp/support/time.h"
#include "intrinsic/assets/dependencies/utils.h"
#include "intrinsic/assets/interface_utils.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/assets/services/proto/v1/service_state.grpc.pb.h"
#include "intrinsic/assets/services/proto/v1/service_state.pb.h"
#include "intrinsic/connect/cc/grpc/channel.h"
#include "intrinsic/manipulation/skills/enable_gripper.pb.h"
#include "intrinsic/manipulation/skills/enable_gripper_error_codes.h"
#include "intrinsic/manipulation/skills/gripper_skill_errors.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/skills/proto/skill_service.pb.h"
#include "intrinsic/skills/proto/skills.pb.h"
#include "intrinsic/stats/scoped_span.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace skills {
namespace {

std::string ServiceStateInterfaceUri() {
  return absl::StrCat(
      ::intrinsic::assets::kGrpcUriPrefix,
      intrinsic_proto::services::v1::ServiceState::service_full_name());
}

}  // namespace

std::unique_ptr<SkillInterface> EnableGripper::CreateSkill() {
  return std::make_unique<EnableGripper>();
}

absl::StatusOr<intrinsic_proto::skills::Footprint> EnableGripper::GetFootprint(
    const GetFootprintRequest& request, GetFootprintContext& context) const {
  const stats::ScopedSpan span("skills.EnableGripper/GetFootprint");

  return intrinsic_proto::skills::Footprint();
}

absl::StatusOr<std::unique_ptr<google::protobuf::Message>>
EnableGripper::Execute(const ExecuteRequest& request, ExecuteContext& context) {
  const stats::ScopedSpan span("skills.EnableGripper/Execute");

  INTR_ASSIGN_OR_RETURN(
      auto params,
      request.params<intrinsic_proto::skills::EnableGripperParams>());

  if (context.canceller().cancelled()) {
    return absl::CancelledError("Enable Gripper skill cancelled.");
  }

  absl::StatusOr<std::shared_ptr<grpc::Channel>> channel =
      intrinsic::assets::dependencies::Connect(params.gripper(),
                                               ServiceStateInterfaceUri());
  if (!channel.ok()) {
    return StatusBuilder(
        "", kGripperServiceErrorCode,
        {.user_message =
             absl::StrCat("Failed to connect to gripper ServiceState service: ",
                          channel.status().message()),
         .debug_message = channel.status().ToString(),
         .generic_code = channel.status().code()});
  }
  if (absl::Status ready_status = intrinsic::connect::WaitForChannelReady(
          *channel, intrinsic::connect::kGrpcClientConnectDefaultTimeout);
      !ready_status.ok()) {
    return GripperServiceError(kGripperServiceUnreachableErrorCode,
                               "Gripper ServiceState service is unreachable",
                               ready_status);
  }

  auto client = intrinsic_proto::services::v1::ServiceState::NewStub(*channel);
  if (client == nullptr) {
    return absl::InternalError("Failed to create gripper ServiceState client.");
  }

  {
    grpc::ClientContext client_context;
    constexpr const absl::Duration kGpioClientTimeout = absl::Seconds(5);
    client_context.set_deadline(absl::Now() + kGpioClientTimeout);
    intrinsic_proto::services::v1::EnableRequest request;
    intrinsic_proto::services::v1::EnableResponse response;
    if (context.canceller().cancelled()) {
      return absl::CancelledError("Enable Gripper skill cancelled.");
    }
    auto status = client->Enable(&client_context, request, &response);
    if (!status.ok()) {
      const absl::Status absl_status = ToAbslStatus(status);
      if (absl_status.code() == absl::StatusCode::kUnimplemented) {
        return StatusBuilder(
            "", kEnableGripperServiceStateNotSupportedErrorCode,
            {.user_message =
                 "The gripper does not support ServiceState or is not "
                 "accessible through this skill. Please verify that the "
                 "gripper service's manifest contains `service_state_config` "
                 "with the `INTRINSIC_PROTO_SERVICES_V1_SERVICE_STATE` service "
                 "version.",
             .debug_message = absl_status.ToString(),
             .generic_code = absl::StatusCode::kUnimplemented});
      }
      // Transport failures mean the service cannot be reached; any other
      // failure names the fault that keeps the gripper from being enabled.
      const uint32_t error_code =
          (absl_status.code() == absl::StatusCode::kUnavailable ||
           absl_status.code() == absl::StatusCode::kDeadlineExceeded)
              ? kGripperServiceUnreachableErrorCode
              : kGripperServiceErrorCode;
      return GripperServiceError(error_code,
                                 "Failed to enable gripper using ServiceState",
                                 absl_status);
    }
  }

  return nullptr;
}

absl::StatusOr<std::unique_ptr<::google::protobuf::Message>>
EnableGripper::Preview(const PreviewRequest& request, PreviewContext& context) {
  return nullptr;
}

}  // namespace skills
}  // namespace intrinsic
