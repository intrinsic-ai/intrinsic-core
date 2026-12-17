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

#include "intrinsic/simulation/gazebo/plugins/grippers/pid_joint_util.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "gz/math/Matrix3.hh"
#include "gz/math/PID.hh"
#include "gz/math/Pose3.hh"
#include "gz/math/Vector3.hh"
#include "gz/sim/Entity.hh"
#include "gz/sim/EntityComponentManager.hh"
#include "gz/sim/Util.hh"
#include "gz/sim/components/ChildLinkName.hh"
#include "gz/sim/components/Inertial.hh"
#include "gz/sim/components/JointAxis.hh"
#include "gz/sim/components/JointType.hh"
#include "gz/sim/components/Pose.hh"
#include "intrinsic/simulation/gazebo/plugins/joint_device_util.h"
#include "intrinsic/simulation/gazebo/plugins/link_device_util.h"
#include "intrinsic/util/status/status_macros.h"
#include "sdf/Element.hh"
#include "sdf/Error.hh"
#include "sdf/Joint.hh"
#include "sdf/JointAxis.hh"

namespace intrinsic {
namespace simulation {
namespace {

// Fallback gains are chosen assuming a generalized mass of 1.
constexpr double kFallbackGainKp =
    kTargetPIDJointPositionClosedLoopFreqRadPerSec *
    kTargetPIDJointPositionClosedLoopFreqRadPerSec;
constexpr double kFallbackGainKd =
    2 * kTargetPIDJointPositionClosedLoopFreqRadPerSec;

constexpr char kElementNameKpGain[] = "kp";
constexpr char kElementNameKiGain[] = "ki";
constexpr char kElementNameKdGain[] = "kd";
constexpr char kGainElementName[] = "gains";

constexpr char kJointNameElementName[] = "joint";

using ::gz::sim::Entity;
using ::gz::sim::EntityComponentManager;

absl::StatusOr<double> GetJointGeneralizedMass(
    Entity joint_entity, const EntityComponentManager& ecm) {
  std::optional<::sdf::JointType> joint_type =
      ecm.ComponentData<::gz::sim::components::JointType>(joint_entity);
  if (!joint_type.has_value()) {
    return FailedPreconditionErrorBuilder()
           << "ECM does not have a JointType component";
  }
  switch (*joint_type) {
    case ::sdf::JointType::PRISMATIC: {
      return GetChildLinkTotalMass(joint_entity,
                                   kJointDeviceJointNameScopeSeparator, ecm);
      break;
    }
    case ::sdf::JointType::REVOLUTE: {
      return GetChildLinkTotalInertia(joint_entity,
                                      kJointDeviceJointNameScopeSeparator, ecm);
      break;
    }
    default:
      return InvalidArgumentErrorBuilder()
             << "Unsupported joint type " << static_cast<int>(*joint_type);
  }
}

absl::StatusOr<double> GetCriticalDampingDGain(
    double p_gain, Entity joint_entity, const EntityComponentManager& ecm) {
  INTR_ASSIGN_OR_RETURN(double joint_generalized_mass,
                        GetJointGeneralizedMass(joint_entity, ecm));
  // Ref: https://en.wikipedia.org/wiki/Damping#Damping_ratio_definition
  return 2.0 * sqrt(p_gain * joint_generalized_mass);
}

struct PDGains {
  double p_gain;
  double d_gain;
};

absl::StatusOr<PDGains> GetStablePDGains(Entity joint_entity,
                                         const EntityComponentManager& ecm,
                                         double omega) {
  INTR_ASSIGN_OR_RETURN(double joint_generalized_mass,
                        GetJointGeneralizedMass(joint_entity, ecm));

  // Ref: https://en.wikipedia.org/wiki/Damping#Damping_ratio_definition
  double kp = omega * omega * joint_generalized_mass;
  double kd = 2.0 * omega * joint_generalized_mass;
  return PDGains{.p_gain = kp, .d_gain = kd};
}

absl::StatusOr<double> ComputeRigidSubtreeGeneralizedMass(
    Entity joint_entity, Entity root_child_link, ::sdf::JointType joint_type,
    const absl::flat_hash_set<Entity>& attached_links,
    const EntityComponentManager& ecm) {
  if (joint_type == ::sdf::JointType::PRISMATIC) {
    double total_mass = 0.0;
    for (const Entity link : attached_links) {
      const auto* inertial =
          ecm.Component<::gz::sim::components::Inertial>(link);
      if (inertial != nullptr) {
        total_mass += inertial->Data().MassMatrix().Mass();
      }
    }
    return total_mass;
  }
  if (joint_type == ::sdf::JointType::REVOLUTE) {
    const auto* axis_comp =
        ecm.Component<::gz::sim::components::JointAxis>(joint_entity);
    if (axis_comp == nullptr) {
      return InvalidArgumentErrorBuilder()
             << "Joint axis not found for given joint entity.";
    }
    ::gz::math::Vector3d axis_in_joint;
    const ::sdf::Errors errors = axis_comp->Data().ResolveXyz(axis_in_joint);
    if (!errors.empty()) {
      return InternalErrorBuilder()
             << "Could not resolve joint axis. SDF errors: " << errors;
    }
    const ::gz::math::Pose3d child_link_t_joint =
        ecm.ComponentData<::gz::sim::components::Pose>(joint_entity)
            .value_or(::gz::math::Pose3d::Zero);
    const ::gz::math::Pose3d joint_world_pose =
        ::gz::sim::worldPose(root_child_link, ecm) * child_link_t_joint;
    const ::gz::math::Vector3d axis_world =
        joint_world_pose.Rot().RotateVector(axis_in_joint).Normalized();

    double total_inertia = 0.0;
    for (const Entity link : attached_links) {
      const auto* inertial =
          ecm.Component<::gz::sim::components::Inertial>(link);
      if (inertial == nullptr) {
        continue;
      }
      const double mass = inertial->Data().MassMatrix().Mass();
      const ::gz::math::Pose3d link_world_pose =
          ::gz::sim::worldPose(link, ecm);
      const ::gz::math::Pose3d com_world_pose =
          link_world_pose * inertial->Data().Pose();
      // Parallel axis theorem: I_about_axis = a^T * I_com_world * a + m * d^2.
      const ::gz::math::Vector3d axis_in_com =
          com_world_pose.Rot().Inverse().RotateVector(axis_world);
      const ::gz::math::Matrix3d moi = inertial->Data().MassMatrix().Moi();
      const double i_com = axis_in_com.Dot(moi * axis_in_com);
      const ::gz::math::Vector3d r =
          com_world_pose.Pos() - joint_world_pose.Pos();
      const double r_perp_sq = r.Cross(axis_world).SquaredLength();
      total_inertia += i_com + mass * r_perp_sq;
    }
    return total_inertia;
  }
  return InvalidArgumentErrorBuilder()
         << "Unsupported joint type " << static_cast<int>(joint_type);
}

struct SdfPIDGains {
  std::optional<double> kp;
  std::optional<double> ki;
  std::optional<double> kd;

  void SetMissingGainsFrom(const SdfPIDGains& other) {
    if (!kp.has_value() && other.kp.has_value()) {
      kp = other.kp;
    }
    if (!ki.has_value() && other.ki.has_value()) {
      ki = other.ki;
    }
    if (!kd.has_value() && other.kd.has_value()) {
      kd = other.kd;
    }
  }

  gz::math::PID ToPid() const {
    return gz::math::PID(kp.value_or(kFallbackGainKp), ki.value_or(0),
                         kd.value_or(kFallbackGainKd));
  }
};
SdfPIDGains GetSdfPIDGains(const ::sdf::Element* absl_nonnull gains_element) {
  SdfPIDGains result;
  if (auto kp_element = gains_element->FindElement(kElementNameKpGain);
      kp_element != nullptr) {
    result.kp = kp_element->Get<double>();
  }
  if (auto ki_element = gains_element->FindElement(kElementNameKiGain);
      ki_element != nullptr) {
    result.ki = ki_element->Get<double>();
  }
  if (auto kd_element = gains_element->FindElement(kElementNameKdGain);
      kd_element != nullptr) {
    result.kd = kd_element->Get<double>();
  }
  return result;
}

absl::StatusOr<PIDJoint> GetPIDJoint(
    const ::sdf::Element* absl_nonnull joint_element, Entity parent_entity,
    const EntityComponentManager& ecm, SdfPIDGains sdf_default_gains) {
  std::string joint_name;
  if (joint_element->HasAttribute("name")) {
    joint_name = joint_element->GetAttribute("name")->GetAsString();
  } else {
    joint_name = joint_element->Get<std::string>();
  }
  if (joint_name.empty()) {
    return absl::InvalidArgumentError("Joint name is empty.");
  }
  SdfPIDGains gains = GetSdfPIDGains(joint_element);
  gains.SetMissingGainsFrom(sdf_default_gains);
  if (gains.ki.has_value() &&
      (!gains.kp.has_value() || !gains.kd.has_value())) {
    LOG(WARNING)
        << "Ki gain is set but either kp or kd gain is not set for joint '"
        << joint_name << "'. Ignoring ki gain.";
    gains.ki = std::nullopt;
  }
  if (gains.kd.has_value() && !gains.kp.has_value()) {
    LOG(WARNING) << "Kd gain is set but kp gain is not set for joint '"
                 << joint_name << "'. Ignoring kd gain.";
    gains.kd = std::nullopt;
  }
  INTR_ASSIGN_OR_RETURN(
      Entity joint_entity,
      GetJointEntityFromRelativeScopedName(
          joint_name, kJointDeviceJointNameScopeSeparator, parent_entity, ecm));
  bool auto_compute_gains = false;
  if (gains.kp.has_value() && !gains.kd.has_value()) {
    // If only kp is set, try to set kd to critical damping.
    absl::StatusOr<double> critical_d =
        GetCriticalDampingDGain(*gains.kp, joint_entity, ecm);
    LOG_IF(WARNING, !critical_d.ok())
        << "Could not compute critical damping for joint '" << joint_name
        << "'. Error: " << critical_d.status();
    gains.kd = critical_d.value_or(kFallbackGainKd);
  } else if (!gains.kp.has_value()) {
    // If neither kp nor kd is set, try to set kp and kd for stable control.
    auto_compute_gains = true;
    absl::StatusOr<PDGains> stable_pd_gains = GetStablePDGains(
        joint_entity, ecm, kTargetPIDJointPositionClosedLoopFreqRadPerSec);
    LOG_IF(WARNING, !stable_pd_gains.ok())
        << "Could not compute stable PD gains for joint '" << joint_name
        << "'. Error: " << stable_pd_gains.status();
    gains.kp = stable_pd_gains.ok() ? stable_pd_gains->p_gain : kFallbackGainKp;
    gains.kd = stable_pd_gains.ok() ? stable_pd_gains->d_gain : kFallbackGainKd;
  }
  CHECK(gains.kp.has_value());
  CHECK(gains.kd.has_value());
  LOG(INFO) << "Set PID gains for joint '" << joint_name
            << "', kp = " << *gains.kp << ", ki = " << gains.ki.value_or(0)
            << ", kd = " << *gains.kd;
  return PIDJoint{.joint_entity = joint_entity,
                  .pid = gains.ToPid(),
                  .joint_name = std::move(joint_name),
                  .auto_compute_gains = auto_compute_gains};
}
}  // namespace

double ComputeTargetClosedLoopFreq(double dt_sec) {
  if (dt_sec > 0.0) {
    return std::min(kTargetPIDJointPositionClosedLoopFreqRadPerSec,
                    kMaxPIDClosedLoopFreqDtProduct / dt_sec);
  }
  return kTargetPIDJointPositionClosedLoopFreqRadPerSec;
}

absl::StatusOr<::gz::math::PID> ComputeDynamicStablePID(
    Entity joint_entity, const EntityComponentManager& ecm, double dt_sec,
    const absl::flat_hash_set<Entity>& exclude_joints) {
  std::optional<::sdf::JointType> joint_type =
      ecm.ComponentData<::gz::sim::components::JointType>(joint_entity);
  if (!joint_type.has_value()) {
    return FailedPreconditionErrorBuilder()
           << "ECM does not have a JointType component";
  }
  const auto* child_link_name =
      ecm.Component<::gz::sim::components::ChildLinkName>(joint_entity);
  if (child_link_name == nullptr) {
    return FailedPreconditionErrorBuilder()
           << "ECM does not have a ChildLinkName component";
  }
  INTR_ASSIGN_OR_RETURN(
      const Entity root_child_link,
      GetLinkEntityFromRelativeScopedName(child_link_name->Data(),
                                          kLinkDeviceLinkNameScopeSeparator,
                                          ecm.ParentEntity(joint_entity), ecm));
  const absl::flat_hash_set<Entity> attached_links = GetRigidlyAttachedLinks(
      root_child_link, ecm, exclude_joints, /*stop_links=*/{});
  INTR_ASSIGN_OR_RETURN(
      const double total_generalized_mass,
      ComputeRigidSubtreeGeneralizedMass(joint_entity, root_child_link,
                                         *joint_type, attached_links, ecm));
  const double omega = ComputeTargetClosedLoopFreq(dt_sec);
  const double kp = omega * omega * total_generalized_mass;
  const double kd = 2.0 * omega * total_generalized_mass;
  return ::gz::math::PID(kp, 0.0, kd);
}

absl::StatusOr<std::vector<PIDJoint>> GetPIDJoints(
    const Entity& entity, const ::sdf::Element* sdf_element,
    EntityComponentManager& ecm) {
  if (sdf_element == nullptr) {
    return absl::InvalidArgumentError("SDF element is null.");
  }
  SdfPIDGains sdf_default_gains;
  if (auto gains_element = sdf_element->FindElement(kGainElementName);
      gains_element != nullptr) {
    sdf_default_gains = GetSdfPIDGains(gains_element.get());
  }

  std::vector<PIDJoint> result;
  for (auto joint_element = sdf_element->FindElement(kJointNameElementName);
       joint_element != nullptr;
       joint_element = joint_element->GetNextElement(kJointNameElementName)) {
    absl::StatusOr<PIDJoint> pid_joint =
        GetPIDJoint(joint_element.get(), entity, ecm, sdf_default_gains);
    if (!pid_joint.ok()) {
      LOG(ERROR) << "Failed to get PID joint, error: " << pid_joint.status()
                 << ", for joint xml: "
                 << joint_element->ToString(/*_prefix=*/"");
    } else {
      result.push_back(*pid_joint);
    }
  }
  return result;
}

}  // namespace simulation
}  // namespace intrinsic
