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

load("//bazel:xacro.bzl", "xacro_file")
load("//intrinsic_sdk/intrinsic/scene/build_defs:sdf_scene_object.bzl", "sdf_scene_object")

package(default_visibility = [
    "//visibility:public",
])

exports_files([
    "fr3.sdf.xacro",
    "fr3_joint_positions.pbtxt",
])

filegroup(
    name = "franka_fr3",
    srcs = [
        "default_fr3_ee_inertial.yaml",
        "default_fr3_flange_to_tip_pose.yaml",
        "fr3.xacro",
        "fr3_base.xacro",
        "fr3_ee.xacro",
    ],
)

xacro_file(
    name = "fr3_xacro",
    src = "fr3.sdf.xacro",
    out = "fr3.sdf",
    arguments = {"ik_solver": "kinematic_chain"},
    data = [":franka_fr3"],
    visibility = ["//visibility:private"],
)

sdf_scene_object(
    name = "fr3_scene_object",
    src = "fr3.sdf",
    sdf_assets = [
        "@franka_description//:fr3_resources",
    ],
    updates_pbtxts = [
        "fr3_joint_positions.pbtxt",
    ],
)
