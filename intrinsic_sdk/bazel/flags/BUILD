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

load("@bazel_skylib//rules:common_settings.bzl", "bool_flag")

package(default_visibility = ["//visibility:public"])

# Flags that guard incompatible changes to the Bazel rules of the SDK.
#
# See README.md for the policy that governs how these flags are named,
# introduced, flipped, and removed.

# Disallows the deprecated exclude_data_from_bundle attribute of intrinsic_data.
bool_flag(
    name = "incompatible_disallow_exclude_data_from_bundle",
    build_setting_default = True,
)

config_setting(
    name = "incompatible_disallow_exclude_data_from_bundle_enabled",
    flag_values = {":incompatible_disallow_exclude_data_from_bundle": "true"},
)

# Disallows using InstalledAssetsResolver in intrinsic_http_image.
bool_flag(
    name = "incompatible_disallow_installed_assets_resolver",
    build_setting_default = False,
)

config_setting(
    name = "incompatible_disallow_installed_assets_resolver_enabled",
    flag_values = {":incompatible_disallow_installed_assets_resolver": "true"},
)
