# AMD's migraphx-libs wheel for ROCm 10.2: the MIGraphX shared libraries. Only
# the C API library is linked; the rest are its runtime dependencies.
load("@rules_cc//cc:defs.bzl", "cc_import", "cc_library")

package(default_visibility = ["//visibility:public"])

cc_import(
    name = "migraphx_c_import",
    shared_library = "migraphx_libs/libmigraphx_c.so.3",
)

cc_library(
    name = "migraphx_c",
    deps = [
        ":migraphx_c_import",
        "@migraphx_headers//:migraphx_headers",
    ],
)

filegroup(
    name = "runtime_libs",
    srcs = glob(["migraphx_libs/*.so*"]),
)
