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

load("//intrinsic_sdk/bazel:container.bzl", "container_image")
load("//intrinsic_sdk/bazel:go_macros.bzl", "go_binary", "go_library")

package(default_visibility = ["//visibility:private"])

# gazelle:ignore

go_library(
    name = "ethercat_device_plugin_lib",
    srcs = [
        "discovery.go",
        "main.go",
        "server.go",
    ] + [],
    importpath = "github.com/intrinsic-ai/insrc/incode/kubernetes/ethercat_device_plugin",
    deps = [
        "//intrinsic_sdk/intrinsic/production:intrinsic",
        "@com_github_fsnotify_fsnotify//:fsnotify",
        "@io_k8s_kubelet//pkg/apis/deviceplugin/v1beta1",
        "@org_golang_google_grpc//:grpc",
        "@org_golang_google_grpc//credentials/insecure",
    ],
)

go_binary(
    name = "ethercat-device-plugin-bin",
    embed = [":ethercat_device_plugin_lib"],
    importpath = "github.com/intrinsic-ai/insrc/incode/kubernetes/ethercat_device_plugin/bin",
)

container_image(
    name = "ethercat-device-plugin-image",
    base = "//intrinsic/kubernetes:base-image-oci",
    data_path = "/",
    files = [":ethercat-device-plugin-bin"],
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)

filegroup(
    name = "ethercat-device-plugin-templates",
    srcs = [
        "templates/ethercat-device-plugin.yaml",
    ],
    visibility = [
        "//intrinsic_runtime/kubernetes/intrinsic_base:__pkg__",
    ],
)
