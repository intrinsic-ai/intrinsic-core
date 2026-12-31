load("//bazel:cc_macros.bzl", "cc_library")

package(
    default_applicable_licenses = ["//third_party/abb_hardware_module:license"],
    default_visibility = ["//visibility:public"],
)

cc_library(
    name = "digital_io_types",
    hdrs = ["digital_io_types.h"],
)

cc_library(
    name = "digital_io_config",
    srcs = ["digital_io_config.cc"],
    hdrs = ["digital_io_config.h"],
    deps = [
        ":digital_io_types",
        "//third_party/abb_hardware_module/abb_hwm:abb_config_cc_proto",
        "@abseil-cpp//absl/container:flat_hash_set",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
    ],
)

cc_library(
    name = "digital_io_backend",
    hdrs = ["digital_io_backend.h"],
    deps = [
        ":digital_io_types",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "@abseil-cpp//absl/status",
    ],
)

cc_library(
    name = "egm_rapid_data_channel",
    srcs = ["egm_rapid_data_channel.cc"],
    hdrs = ["egm_rapid_data_channel.h"],
    deps = [
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
    ],
)

cc_library(
    name = "digital_io_backend_factory",
    srcs = ["digital_io_backend_factory.cc"],
    hdrs = ["digital_io_backend_factory.h"],
    copts = [
        "-fexceptions",
    ],
    features = ["-use_header_modules"],  # Incompatible with -fexceptions.
    deps = [
        ":digital_io_backend",
        ":egm_rapid_data_channel",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//third_party/abb_hardware_module/abb_hwm:abb_config_cc_proto",
        "//third_party/abb_hardware_module/abb_hwm:rws_client",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "digital_io_signal_check",
    srcs = ["digital_io_signal_check.cc"],
    hdrs = ["digital_io_signal_check.h"],
    copts = [
        "-fexceptions",
    ],
    features = ["-use_header_modules"],  # Incompatible with -fexceptions.
    deps = [
        ":digital_io_types",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//third_party/abb_hardware_module/abb_hwm:rws_client",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
    ],
)
