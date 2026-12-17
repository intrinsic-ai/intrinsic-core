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

#include "intrinsic/icon/hardware_modules/fanuc/limit_provider_service.h"

#include <optional>

#include "grpcpp/server_context.h"
#include "grpcpp/support/server_callback.h"
#include "grpcpp/support/status.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"
#include "intrinsic/icon/proto/limit_provider_service.pb.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/kinematics/types/joint_limits.pb.h"
#include "intrinsic/kinematics/types/joint_limits_xd.h"
#include "intrinsic/util/status/status_conversion_grpc.h"

namespace intrinsic::icon {

LimitProviderService::LimitProviderService(
    const fanuc::stream_motion::Limits& fanuc_limits,
    double max_payload_mass_kg)
    : fanuc_limits_(fanuc_limits), max_payload_mass_kg_(max_payload_mass_kg) {}

grpc::ServerUnaryReactor* LimitProviderService::GetAllowedLimits(
    grpc::CallbackServerContext* context,
    const intrinsic_proto::icon::GetAllowedLimitsRequest* request,
    intrinsic_proto::icon::GetAllowedLimitsResponse* response) {
  const double payload_mass_kg = request->has_payload_mass_kg()
                                     ? request->payload_mass_kg()
                                     : max_payload_mass_kg_;
  const double tcp_speed = request->has_max_tcp_speed()
                               ? request->max_tcp_speed()
                               : fanuc_limits_.max_tcp_speed;

  auto* reactor = context->DefaultReactor();
  RealtimeStatusOr<JointLimits> allowed_system_limits =
      fanuc::stream_motion::SystemLimitsFromFanucLimits(
          fanuc_limits_.zero_payload_limits, fanuc_limits_.max_payload_limits,
          tcp_speed / fanuc_limits_.max_tcp_speed,
          payload_mass_kg / max_payload_mass_kg_);
  if (!allowed_system_limits.ok()) {
    reactor->Finish(ToGrpcStatus(allowed_system_limits.status()));
    return reactor;
  }

  intrinsic_proto::JointLimitsUpdate& system_limits =
      *response->mutable_system_limits();
  system_limits =
      ToJointLimitsUpdate(JointLimitsXd::Create(*allowed_system_limits));
  system_limits.clear_max_position();
  system_limits.clear_min_position();
  system_limits.clear_max_effort();

  JointLimits allowed_application_limits =
      fanuc::stream_motion::ApplicationLimitsFromSystemLimits(
          *allowed_system_limits);

  intrinsic_proto::JointLimitsUpdate& application_limits =
      *response->mutable_application_limits();
  application_limits =
      ToJointLimitsUpdate(JointLimitsXd::Create(allowed_application_limits));
  application_limits.clear_max_position();
  application_limits.clear_min_position();
  application_limits.clear_max_effort();

  response->set_max_tcp_speed(tcp_speed);
  response->set_payload_mass_kg(payload_mass_kg);

  reactor->Finish(grpc::Status::OK);
  return reactor;
}

}  // namespace intrinsic::icon
