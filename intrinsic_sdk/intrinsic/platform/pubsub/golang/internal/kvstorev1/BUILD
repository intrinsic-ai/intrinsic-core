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

load("//intrinsic_sdk/bazel:go_macros.bzl", "go_library")

package(default_visibility = ["//intrinsic_sdk/intrinsic/platform/pubsub/golang:__subpackages__"])

go_library(
    name = "kvstorev1",
    srcs = ["kvstorev1.go"],
    importpath = "intrinsic/platform/pubsub/golang/internal/kvstorev1",
    deps = [
        "//intrinsic_sdk/intrinsic/platform/pubsub/golang:kvstore",
        "@org_golang_google_protobuf//types/known/anypb",
    ],
)
