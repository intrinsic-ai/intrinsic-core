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

#ifndef INTRINSIC_ICON_EQUIPMENT_RESOLVED_DEPENDENCY_UTILS_H_
#define INTRINSIC_ICON_EQUIPMENT_RESOLVED_DEPENDENCY_UTILS_H_

#include <memory>
#include <string>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/assets/proto/v1/resolved_dependency.pb.h"
#include "intrinsic/connect/cc/grpc/channel.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/icon/proto/v1/types.pb.h"
#include "intrinsic/util/grpc/channel_interface.h"
#include "intrinsic/world/objects/kinematic_object.h"
#include "intrinsic/world/objects/object_world_client.h"
#include "intrinsic/world/proto/object_world_refs.pb.h"

namespace intrinsic {
namespace icon {

inline constexpr absl::string_view kHalAdioPartTypeName = "HalADIOPart";
inline constexpr absl::string_view kHalArmPartTypeName = "HalArmPart";
inline constexpr absl::string_view kHalForceTorqueSensorPartTypeName =
    "HalForceTorqueSensorPart";
inline constexpr absl::string_view kHalLinearGripperPartTypeName =
    "HalLinearGripperPart";
inline constexpr absl::string_view kHalRangefinderPartTypeName =
    "HalRangefinderPart";

// Pairs an ICON position part name with its corresponding kinematic object in
// the object world.
struct PositionPartWithObject {
  std::string part_name;
  world::KinematicObject kinematic_object;
};

// Combines a Channel (i.e. a connection to the ICON Application Layer) with
// part names and hardware resource mappings queried from a ResolvedDependency.
struct IconResolvedDependency {
  using PartType = std::string;
  using PartName = std::string;
  using HardwareResourceName = std::string;
  using HardwareResourceNameByPartName =
      absl::flat_hash_map<PartName, HardwareResourceName>;
  using PartConfigByPartName =
      absl::flat_hash_map<PartName, intrinsic_proto::icon::v1::PartConfig>;

  std::shared_ptr<ChannelInterface> channel;
  // Maps each `PartConfig::part_type_name` (e.g. "HalArmPart") to a map of
  // `PartConfig::name` -> `PartConfig::hardware_resource_name`. Guaranteed to
  // contain a non-empty `HardwareResourceName` for every entry.
  absl::flat_hash_map<PartType, HardwareResourceNameByPartName> parts;
  // Maps each `PartConfig::name` to the full `PartConfig` returned by the ICON
  // server's `GetConfig()`.
  PartConfigByPartName part_configs;
  // The ICON server name (`ServerConfig::name`) returned by `GetConfig()`. When
  // ICON runs as an asset, this is the name of its asset instance.
  std::string server_name;

  // Resolves a position part name and its corresponding `KinematicObject` in
  // `world` from `parts`.
  //
  // If `arm_part` is omitted or empty, requires `parts` to have a single
  // `"HalArmPart"` entry and looks up its kinematic object using its
  // `hardware_resource_name`. If `arm_part` is provided and non-empty, looks up
  // the kinematic object from `arm_part` in `world` and matches its name
  // against the `hardware_resource_name`s of the `"HalArmPart"` entries in
  // `parts`.
  absl::StatusOr<PositionPartWithObject> GetPositionPartAndKinematicObject(
      const world::ObjectWorldClient& world,
      const intrinsic_proto::world::ObjectReference& arm_part = {}) const;

  // Returns the list of ADIO (`"HalADIOPart"`) part names from `parts` sorted
  // in ascending lexicographical order, or an `InvalidArgumentError` if no
  // ADIO parts are present.
  absl::StatusOr<std::vector<PartName>> GetAdioPartNames() const;

  // The following `Get*PartName()` helpers check `parts` for the respective HAL
  // part type.
  // Return the name of the part if there is exactly one part of that type.
  // Return an `InvalidArgumentError` if there are no such parts, or if there is
  // more than one (in which case the caller has to ask the user to select one).
  //
  // Skills that let users optionally specify a part name should use a
  // user-provided part name as-is (so that any ICON part supporting the
  // required feature interfaces can be used) and only call these helpers if the
  // part name was omitted.

  // Returns the name of the single `"HalADIOPart"` part.
  absl::StatusOr<PartName> GetAdioPartName() const;

  // Returns the name of the single `"HalLinearGripperPart"` part.
  absl::StatusOr<PartName> GetGripperPartName() const;

  // Returns the name of the single `"HalForceTorqueSensorPart"` part.
  absl::StatusOr<PartName> GetForceTorqueSensorPartName() const;

  // Returns the name of the single `"HalRangefinderPart"` part.
  absl::StatusOr<PartName> GetRangefinderPartName() const;

  // Returns the `force_control_settings` from the
  // `HalForceTorqueSensorPartConfig` of the part named
  // `force_torque_sensor_part` in `part_configs`.
  //
  // Returns an `InvalidArgumentError` if `force_torque_sensor_part` does not
  // exist, if its config is not a `HalForceTorqueSensorPartConfig`, or if that
  // config does not set `force_control_settings`.
  absl::StatusOr<intrinsic_proto::icon::ForceControlSettings>
  GetForceControlSettings(absl::string_view force_torque_sensor_part) const;
};

// Returns a new `assets::dependencies::DefaultChannelFactory` for ICON
// connections, configured with `connect::UnlimitedMessageSizeGrpcChannelArgs()`
// because ICON returns long trajectories.
std::unique_ptr<assets::dependencies::ChannelFactory>
DefaultIconChannelFactory();

// Connects to the ICON Application Layer at `resolved_dependency`, queries
// `GetConfig()`, and populates `IconResolvedDependency::parts` keyed by
// `part_type_name` and `name`, `IconResolvedDependency::part_configs` keyed by
// `name`, and `IconResolvedDependency::server_name`.
//
// Returns an error if the connection is not made within `timeout`, if the
// dependency configuration is malformed, or if any part in the ICON server
// config has an empty `part_type_name` or `hardware_resource_name`.
//
// Equivalent to calling the overload below with `*DefaultIconChannelFactory()`.
absl::StatusOr<IconResolvedDependency> ConnectToIconResolvedDependency(
    const intrinsic_proto::assets::v1::ResolvedDependency& resolved_dependency,
    absl::Duration timeout = connect::kGrpcClientConnectDefaultTimeout);

// Same as above, but connects via `channel_factory`. Production callers should
// use `DefaultIconChannelFactory()`. Custom factories should configure their
// channels with `connect::UnlimitedMessageSizeGrpcChannelArgs()` so that long
// trajectories are not rejected.
absl::StatusOr<IconResolvedDependency> ConnectToIconResolvedDependency(
    const intrinsic_proto::assets::v1::ResolvedDependency& resolved_dependency,
    const assets::dependencies::ChannelFactory& channel_factory,
    absl::Duration timeout = connect::kGrpcClientConnectDefaultTimeout);

}  // namespace icon
}  // namespace intrinsic

#endif  // INTRINSIC_ICON_EQUIPMENT_RESOLVED_DEPENDENCY_UTILS_H_
