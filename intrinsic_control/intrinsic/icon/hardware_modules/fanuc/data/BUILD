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
    [
        "BUILD",
        # IO Mapping for a FANUC robot. Created by configuring the DIOs on the FANUC teach pendant and
        # then downloading the configuration file from the teach pendant via USB or via web server.
        # It only maps the UO to rack 0 slot 0 start 1001 and the UI to rack 0 slot 0 start 1021.
        "DIOCFGSV.IO",
    ],
    visibility = [
        "//intrinsic_control/intrinsic/icon/hardware_modules/fanuc:__subpackages__",
    ],
)
