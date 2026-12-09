load("@rules_license//rules:license.bzl", "license")
load("//bazel:cc_macros.bzl", "cc_library")

package(
    default_applicable_licenses = [":license"],
    default_visibility = ["//visibility:public"],
)

exports_files(["LICENSE"])

license(
    name = "license",
    package_name = "meshoptimizer",
    license_kinds = [
        "@rules_license//licenses/spdx:MIT",
    ],
    license_text = "LICENSE",
    package_url = "https://github.com/zeux/meshoptimizer",
)

cc_library(
    name = "simplifier",
    srcs = ["simplifier.cpp"],
    hdrs = ["simplifier.h"],
    # Temporary fork until upstream ships the collapse callback (see README.md),
    # so it isn't public.
    visibility = ["//intrinsic_sdk/intrinsic/geometry/internal/mesh_simplification:__pkg__"],
    deps = [
        "@meshoptimizer",
    ],
)
