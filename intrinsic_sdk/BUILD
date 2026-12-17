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

exports_files(
    srcs = ["requirements.in"],
    visibility = [
        "//:__pkg__",
        "//intrinsic_sdk/intrinsic/production/external:__pkg__",
        "//incode/ml/services/tools/docker/triton:__pkg__",
    ],
)

filegroup(
    name = "export_targets",
    testonly = True,
    srcs = [
        "//intrinsic_sdk/intrinsic/assets/data:fake_data_assets_cc",
        "//intrinsic_sdk/intrinsic/assets/data:fake_data_assets_py",
        "//intrinsic_sdk/intrinsic/assets/data:fakedataassets",
        "//intrinsic_sdk/intrinsic/scene/build_defs/tests:export_targets",
    ],
)

test_suite(
    name = "export_test_targets",
    tests = [
        "//intrinsic_sdk/intrinsic/assets/data:fake_data_assets_cc_test",
        "//intrinsic_sdk/intrinsic/assets/data:fake_data_assets_py_test",
        "//intrinsic_sdk/intrinsic/assets/data:fakedataassets_test",
        "//intrinsic_sdk/intrinsic/eigenmath/python:pose3_test",
        "//intrinsic_sdk/intrinsic/math/python:data_types_test",
        "//intrinsic_sdk/intrinsic/math/python:math_test_test",
        "//intrinsic_sdk/intrinsic/math/python:math_types_test",
        "//intrinsic_sdk/intrinsic/math/python:pose3_test",
        "//intrinsic_sdk/intrinsic/math/python:proto_conversion_test",
        "//intrinsic_sdk/intrinsic/math/python:quaternion_test",
        "//intrinsic_sdk/intrinsic/math/python:ros_proto_conversion_test",
        "//intrinsic_sdk/intrinsic/math/python:rotation3_test",
        "//intrinsic_sdk/intrinsic/scene/build_defs/tests:export_test_targets",
        "//intrinsic_sdk/intrinsic/scene/sdf/testing:xml_matchers_test",
    ],
)
