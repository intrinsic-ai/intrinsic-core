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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_LIMIT_PROVIDER_SERVICE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_LIMIT_PROVIDER_SERVICE_H_

#include <optional>

#include "grpcpp/server_context.h"
#include "grpcpp/support/server_callback.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/limit_utils.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/stream_motion_interface.h"
#include "intrinsic/icon/proto/limit_provider_service.grpc.pb.h"
#include "intrinsic/icon/proto/limit_provider_service.pb.h"

namespace intrinsic::icon {

class LimitProviderService
    : public intrinsic_proto::icon::LimitProviderService::CallbackService {
 public:
  LimitProviderService(const fanuc::stream_motion::Limits& fanuc_limits,
                       double max_payload_mass_kg);

  grpc::ServerUnaryReactor* GetAllowedLimits(
      grpc::CallbackServerContext* context,
      const intrinsic_proto::icon::GetAllowedLimitsRequest* request,
      intrinsic_proto::icon::GetAllowedLimitsResponse* response) override;

 private:
  fanuc::stream_motion::Limits fanuc_limits_;
  double max_payload_mass_kg_;
};

}  // namespace intrinsic::icon

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_LIMIT_PROVIDER_SERVICE_H_
