# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Provides way to define allowlists used in starlark rules"""

_LISTS = {
    # TODO: b/591551883 - remove exclude_data_from_bundle from intrinsic_data
    # after the 1.40.20270104 PR cutoff (for 1.41.20270201).
    "exclude_data_from_bundle": [
        # keep-sorted start
        "//intrinsic/assets/data/build_defs/tests:data_test_exclude_file",
        # keep-sorted end
    ],
    # TODO: b/402283805 - migrate users of resource_set_shim to other
    # alternatives, such as intrinsic_solution or other offline processing.
    "resource_set_shim": [
        # keep-sorted start
        # keep-sorted end
    ],
    # TODO(b/406857001): migrate users of the old equipment-based dependencies
    # to the new model where dependencies are declared in the skill's parameter.
    "skill_manifest_deps": [
        # keep-sorted start
        "//intrinsic/manipulation/skills/force:move_to_contact_manifest",
        "//intrinsic_control/intrinsic/icon/skills:enable_realtime_control_manifest",
        "//intrinsic_control/intrinsic/icon/skills:update_robot_joint_positions_manifest",
        "//intrinsic_motion_planning/intrinsic/motion_planning/skills:move_robot_manifest",
        "//intrinsic_motion_planning/intrinsic/motion_planning/skills:preplan_motion_manifest",
        "//intrinsic_sdk/intrinsic/skills/examples:adder_skill_manifest",
        # keep-sorted end
    ],
}

def _abs_target(ctx):
    return "//" + ctx.label.package + ":" + ctx.label.name

def in_allowlist(ctx, list_name):
    return _abs_target(ctx) in _LISTS[list_name]
