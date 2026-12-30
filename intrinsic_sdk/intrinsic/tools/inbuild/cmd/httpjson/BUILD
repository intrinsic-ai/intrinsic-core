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

package(
    default_visibility = ["//intrinsic_sdk/intrinsic/tools/inbuild:__subpackages__"],
)

go_library(
    name = "generatemain",
    srcs = ["generatemain.go"],
    embedsrcs = [
        "templates/main.go.template",
    ],
    importpath = "intrinsic/tools/inbuild/cmd/httpjson/generatemain",
    deps = [
        "//intrinsic_sdk/intrinsic/httpjson/any",
        "//intrinsic_sdk/intrinsic/util/proto:descriptor",
        "//intrinsic_sdk/intrinsic/util/proto:protoio",
        "@com_github_spf13_cobra//:go_default_library",
        "@intrinsic_apis//intrinsic/assets/proto:field_metadata_go_proto",
        "@org_golang_google_genproto_googleapis_api//annotations",
        "@org_golang_google_protobuf//proto",
        "@org_golang_google_protobuf//reflect/protodesc:go_default_library",
        "@org_golang_google_protobuf//reflect/protoreflect:go_default_library",
        "@org_golang_google_protobuf//reflect/protoregistry:go_default_library",
        "@org_golang_google_protobuf//types/descriptorpb:go_default_library",
    ],
)

go_library(
    name = "httpjson",
    srcs = ["httpjson.go"],
    importpath = "intrinsic/tools/inbuild/cmd/httpjson",
    deps = [
        ":generatemain",
        "@com_github_spf13_cobra//:cobra",
    ],
)
