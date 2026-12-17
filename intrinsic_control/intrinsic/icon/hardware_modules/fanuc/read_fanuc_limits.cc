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

#include <memory>
#include <optional>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "grpcpp/client_context.h"
#include "intrinsic/icon/proto/cart_space.pb.h"
#include "intrinsic/icon/proto/cart_space_conversion.h"
#include "intrinsic/icon/proto/limit_provider_service.grpc.pb.h"
#include "intrinsic/icon/proto/limit_provider_service.pb.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/kinematics/types/cartesian_limits.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/scene/proto/v1/scene_object_updates.pb.h"
#include "intrinsic/scene/util/scene_object_creation.h"
#include "intrinsic/util/grpc/channel.h"
#include "intrinsic/util/grpc/connection_params.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_macros_grpc.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"
#include "intrinsic/world/proto/object_world_updates.pb.h"
#include "intrinsic/world/proto/robot_payload.pb.h"
#include "ortools/base/helpers.h"
#include "ortools/base/options.h"

ABSL_FLAG(std::string, hwm_instance_name, "",
          "Name of the hardware module instance.");
ABSL_FLAG(std::string, service_address, "[::1]:17081",
          "Address of the service.");
ABSL_FLAG(std::optional<double>, payload_mass_kg, std::nullopt,
          "Payload mass in kg. If unset the maximum payload mass is used.");
ABSL_FLAG(std::optional<double>, max_tcp_speed_mps, std::nullopt,
          "Maximum TCP speed in m/s. If unset, the default maximum TCP speed "
          "is used.");
ABSL_FLAG(std::optional<std::string>, limits_update_output_file, std::nullopt,
          "Output file to write the world updates containing the limits to.");
ABSL_FLAG(std::optional<std::string>, scene_object_update_output_file,
          std::nullopt, "Output file to write the scene object update to.");

namespace intrinsic {
namespace {
constexpr char kUsage[] =
    "\nReads the limits from a Fanuc hardware module.\n\n"
    R"(read_fanuc_limits can be used to read the limits from the hardware module. The
limits can be computed for a specific payload and maximum TCP speed.

Print the limits like this:

read_fanuc_limits --hwm_instance_name=fanuc_hardware_module

Add --limits_update_output_file to create a world update file containing all
updates needed to apply the new limits.

Add --scene_object_update_output_file to create a scene object update file. It
does not contain the joint position limits.
)";

constexpr int kNumJoints = 6;

absl::Status WriteLimitsToFile(
    const intrinsic_proto::icon::GetAllowedLimitsResponse& response,
    absl::string_view robot_name, absl::string_view output_file) {
  intrinsic_proto::world::ObjectWorldUpdates updates;
  intrinsic_proto::world::UpdateObjectJointsRequest& limits_update =
      *updates.add_updates()->mutable_update_object_joints();
  limits_update.mutable_object()->mutable_by_name()->set_object_name(
      robot_name);
  *limits_update.mutable_joint_application_limits() =
      response.application_limits();
  *limits_update.mutable_joint_system_limits() = response.system_limits();

  intrinsic_proto::world::UpdateKinematicObjectPropertiesRequest&
      kinematic_properties_update =
          *updates.add_updates()->mutable_update_kinematic_object_properties();
  kinematic_properties_update.mutable_object()
      ->mutable_by_name()
      ->set_object_name(robot_name);

  CartesianLimits cartesian_limits;
  cartesian_limits.SetUnlimited();

  for (int i = 0; i < 3; ++i) {
    cartesian_limits.max_translational_velocity(i) = response.max_tcp_speed();
    cartesian_limits.min_translational_velocity(i) = -response.max_tcp_speed();
  }

  *kinematic_properties_update.mutable_cartesian_limits() =
      icon::ToProto(cartesian_limits);

  kinematic_properties_update.mutable_mounted_payload()->set_mass_kg(
      response.payload_mass_kg());

  LOG(INFO) << "Writing limits world update file: " << output_file;

  return file::SetTextProto(output_file, updates, file::Defaults());
}

absl::Status WriteSceneObjectUpdate(
    const intrinsic_proto::icon::GetAllowedLimitsResponse& response,
    absl::string_view output_file) {
  JointLimits system_limits, application_limits;
  INTR_RETURN_IF_ERROR(system_limits.SetSize(kNumJoints));
  system_limits.SetUnlimited();
  INTR_RETURN_IF_ERROR(application_limits.SetSize(kNumJoints));
  application_limits.SetUnlimited();

  INTR_ASSIGN_OR_RETURN(
      system_limits,
      UpdateJointLimits(system_limits, response.system_limits()));
  INTR_ASSIGN_OR_RETURN(
      application_limits,
      UpdateJointLimits(application_limits, response.application_limits()));

  intrinsic_proto::scene_object::v1::SceneObjectUpdates scene_object_updates;

  *scene_object_updates.add_updates()->mutable_update_joints() =
      scene_object::ToSceneObjectUpdate(system_limits, application_limits);

  intrinsic_proto::scene_object::v1::CartesianLimitsUpdate&
      cartesian_limits_update =
          *scene_object_updates.add_updates()->mutable_cartesian_limits();
  for (int i = 0; i < 3; ++i) {
    cartesian_limits_update.add_max_translational_velocity(
        response.max_tcp_speed());
    cartesian_limits_update.add_min_translational_velocity(
        -response.max_tcp_speed());
  }

  LOG(INFO) << "Writing scene object update file: " << output_file;

  return file::SetTextProto(output_file, scene_object_updates,
                            file::Defaults());
}

absl::Status ReadFanucLimits() {
  ConnectionParams connection_params =
      ConnectionParams::ResourceInstance(absl::GetFlag(FLAGS_hwm_instance_name),
                                         absl::GetFlag(FLAGS_service_address));

  INTR_ASSIGN_OR_RETURN(auto channel,
                        Channel::MakeFromAddress(connection_params));

  auto stub = intrinsic_proto::icon::LimitProviderService::NewStub(
      channel->GetChannel());

  std::unique_ptr<grpc::ClientContext> context =
      channel->GetClientContextFactory()();

  intrinsic_proto::icon::GetAllowedLimitsRequest request;
  if (absl::GetFlag(FLAGS_payload_mass_kg).has_value()) {
    request.set_payload_mass_kg(*absl::GetFlag(FLAGS_payload_mass_kg));
  }
  if (absl::GetFlag(FLAGS_max_tcp_speed_mps).has_value()) {
    request.set_max_tcp_speed(*absl::GetFlag(FLAGS_max_tcp_speed_mps));
  }
  intrinsic_proto::icon::GetAllowedLimitsResponse response;

  INTR_RETURN_IF_ERROR_GRPC(
      stub->GetAllowedLimits(context.get(), request, &response));

  LOG(INFO) << "Response: " << response;

  if (absl::GetFlag(FLAGS_limits_update_output_file).has_value()) {
    INTR_RETURN_IF_ERROR(
        WriteLimitsToFile(response, absl::GetFlag(FLAGS_hwm_instance_name),
                          *absl::GetFlag(FLAGS_limits_update_output_file)));
  }
  if (absl::GetFlag(FLAGS_scene_object_update_output_file).has_value()) {
    INTR_RETURN_IF_ERROR(WriteSceneObjectUpdate(
        response, *absl::GetFlag(FLAGS_scene_object_update_output_file)));
  }

  return absl::OkStatus();
}
}  // namespace
}  // namespace intrinsic

int main(int argc, char** argv) {
  InitIntrinsic(intrinsic::kUsage, argc, argv);

  CHECK_OK(intrinsic::ReadFanucLimits());

  return 0;
}
