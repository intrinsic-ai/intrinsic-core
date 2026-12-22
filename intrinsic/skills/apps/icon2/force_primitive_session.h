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

#ifndef INTRINSIC_SKILLS_APPS_ICON2_RUN_POLICY_H_
#define INTRINSIC_SKILLS_APPS_ICON2_RUN_POLICY_H_

#include <functional>
#include <memory>
#include <string>

#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_primitive_info.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/icon/control/primitives/force_control/state_machine_builder.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/equipment/resolved_dependency_utils.h"
#include "intrinsic/manipulation/skills/force/force_skill_params.pb.h"
#include "intrinsic/skills/cc/execute_context.h"
#include "intrinsic/skills/cc/get_footprint_context.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/util/grpc/channel_interface.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"

namespace intrinsic::skills {

// Resolved ICON channel, kinematic object, part names, and force control
// settings needed to construct a `ForcePrimitiveSession`.
struct ForceRobotParts {
  std::shared_ptr<ChannelInterface> icon_channel;
  world::KinematicObject robot_object;
  std::string position_part_name;
  std::string force_torque_sensor_part_name;
  intrinsic_proto::icon::ForceControlSettings force_control_settings;
};

// Resolves `ForceRobotParts` from an already-connected
// `IconResolvedDependency`. Resolves the arm part via `arm_part` (or the single
// arm part in the ICON instance if omitted/empty) and the force-torque sensor
// part via `force_torque_sensor_part_name` (or the single
// `HalForceTorqueSensorPart` in the ICON instance if empty).
absl::StatusOr<ForceRobotParts> ResolveForceRobotParts(
    const icon::IconResolvedDependency& icon_resolved_dependency,
    const world::ObjectWorldClient& world,
    const intrinsic_proto::world::ObjectReference& arm_part = {},
    absl::string_view force_torque_sensor_part_name = "");

class ForcePrimitiveSession {
  // Create an ICON session based on force primitives. ForcePrimitiveSession
  // should be used in skills and handles cancellation.
 public:
  // Creates the ForcePrimitiveSession from already-resolved ICON robot parts
  // and force control settings.
  static absl::StatusOr<std::unique_ptr<ForcePrimitiveSession>> Create(
      ExecuteContext& context, const ForceRobotParts& robot_parts,
      const intrinsic_proto::manipulation::skills::ContactStiffnessParams&
          environment_stiffness,
      const intrinsic_proto::world::TransformNodeReference& tool_reference,
      const intrinsic_proto::world::TransformNodeReference&
          task_frame_reference,
      const intrinsic_proto::manipulation::skills::ForceSkillParams&
          force_skill_params = {});

  // Starts the given `state_machine` in ICON. If `enable_instability_detection`
  // is set to true, an instability detection reaction is added to the session.
  absl::Status Start(
      const intrinsic_proto::force::StateMachine& state_machine,
      absl::flat_hash_map<std::string, std::function<void()>> callbacks = {});
  // Waits until the executed state machine is done. Returns an error from an
  // error transition or if the execution was cancelled.
  absl::Status WaitDone();
  // Ends the ICON session and checks for errors during execution. Returns any
  // error defined by an error transition in the statemachine.
  absl::Status End();

  // Stops the running state machine and transitions to the final stop state.
  absl::Status Stop();

  // Returns a StreamWriter to `action_name`.
  absl::StatusOr<std::unique_ptr<
      icon::StreamWriterInterface<icon::ForcePrimitiveInfo::StreamingParams>>>
  StreamWriter(absl::string_view action_name);

  const intrinsic_proto::icon::actions::proto::TaskParams& task_params() const {
    return task_params_;
  }

  const intrinsic_proto::icon::ForceControlSettings& force_control_settings()
      const {
    return force_control_settings_;
  }

  absl::string_view position_part_name() const { return position_part_name_; }

  absl::string_view force_torque_sensor_part_name() const {
    return force_torque_sensor_part_name_;
  }

  ~ForcePrimitiveSession();

 private:
  ForcePrimitiveSession(
      ExecuteContext& context, std::shared_ptr<ChannelInterface> icon_channel,
      absl::string_view position_part_name,
      absl::string_view force_torque_sensor_part_name,
      const intrinsic_proto::icon::actions::proto::TaskParams& task_params,
      const intrinsic_proto::icon::ForceControlSettings& force_control_settings,
      const intrinsic_proto::manipulation::skills::ForceSkillParams&
          force_skill_params);

  // Returns an error if an error is in the error_queue
  absl::Status CheckErrorQueue();
  // Returns an ICON action in the running session.
  absl::StatusOr<icon::Action> GetAction(absl::string_view action_name);

  ExecuteContext& context_;
  std::shared_ptr<ChannelInterface> icon_channel_;
  std::string position_part_name_;
  std::string force_torque_sensor_part_name_;
  const intrinsic_proto::icon::actions::proto::TaskParams task_params_;
  const intrinsic_proto::icon::ForceControlSettings force_control_settings_;
  const intrinsic_proto::manipulation::skills::ForceSkillParams
      force_skill_params_;

  std::unique_ptr<icon::Session> session_;
  Thread cancellation_thread_;
  absl::flat_hash_map<std::string, icon::Action> action_name_to_action_;
  icon::ReactionHandle final_state_done_;
  std::unique_ptr<icon::force_primitive::ErrorQueue> error_queue_;
};

// Computes the footprint for a force skill using a `robot` ResolvedDependency
// and an optional `arm_part`. If `arm_part` is non-empty, looks up the
// kinematic object directly in `context.object_world()` without connecting to
// ICON; otherwise connects to `robot` and resolves its single arm part.
//
// Equivalent to calling the overload below with
// `channel_factory = *icon::DefaultIconChannelFactory()`.
absl::StatusOr<intrinsic_proto::skills::Footprint> GetForceSkillFootprint(
    GetFootprintContext& context,
    const intrinsic_proto::assets::v1::ResolvedDependency& robot,
    const intrinsic_proto::world::ObjectReference& arm_part = {});

// Same as above, but connects to ICON via `channel_factory` when `arm_part` is
// empty. Custom factories should configure their channels with
// `connect::UnlimitedMessageSizeGrpcChannelArgs()`.
absl::StatusOr<intrinsic_proto::skills::Footprint> GetForceSkillFootprint(
    GetFootprintContext& context,
    const intrinsic_proto::assets::v1::ResolvedDependency& robot,
    const assets::dependencies::ChannelFactory& channel_factory,
    const intrinsic_proto::world::ObjectReference& arm_part = {});

}  // namespace intrinsic::skills

#endif  // INTRINSIC_SKILLS_APPS_ICON2_RUN_POLICY_H_
