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

#ifndef INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_CONDITION_BUILDER_H_
#define INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_CONDITION_BUILDER_H_

#include "absl/status/statusor.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/cc_client/condition.h"
#include "intrinsic/icon/control/primitives/force_control/proto/conditions.pb.h"
#include "intrinsic/icon/control/primitives/force_control/proto/force_primitives.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"

namespace intrinsic::icon::force_primitive {

using ConditionPrimitive = intrinsic_proto::force::ConditionPrimitive;

// Builds the ICON condition for the given `condition_primitive` and
// `force_primitive`.
//
// The `force_primitive` and `force_control_settings` are used to determine the
// ICON condition. The conditions depend on the `force_primitive` type and
// parameters.
absl::StatusOr<icon::Condition> BuildCondition(
    const ConditionPrimitive& condition_primitive,
    const intrinsic_proto::force::AllForcePrimitives& force_primitive,
    const intrinsic_proto::icon::ForceControlSettings& force_control_settings);

}  // namespace intrinsic::icon::force_primitive

#endif  // INTRINSIC_ICON_CONTROL_PRIMITIVES_FORCE_CONTROL_CONDITION_BUILDER_H_
