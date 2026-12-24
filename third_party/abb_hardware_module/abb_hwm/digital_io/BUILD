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
        ":egm_digital_io_backend",
        ":egm_io_handshake",
        ":egm_rapid_data_channel",
        ":rws_digital_io_backend",
        ":rws_signal_api",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//third_party/abb_hardware_module/abb_hwm:abb_config_cc_proto",
        "//third_party/abb_hardware_module/abb_hwm:rws_client",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "rws_signal_api",
    srcs = ["rws_signal_api.cc"],
    hdrs = ["rws_signal_api.h"],
    copts = [
        "-fexceptions",
    ],
    features = ["-use_header_modules"],  # Incompatible with -fexceptions.
    deps = [
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//third_party/abb_hardware_module/abb_hwm:rws_client",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
    ],
)

cc_library(
    name = "rws_digital_io_backend",
    srcs = ["rws_digital_io_backend.cc"],
    hdrs = ["rws_digital_io_backend.h"],
    deps = [
        ":digital_io_backend",
        ":digital_io_types",
        ":rws_signal_api",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:async_buffer",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//intrinsic_sdk/intrinsic/util/thread",
        "//intrinsic_sdk/intrinsic/util/thread:stop_token",
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "//intrinsic_sdk/intrinsic/util/thread:thread_utils",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/time",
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

cc_library(
    name = "egm_digital_io_backend",
    srcs = ["egm_digital_io_backend.cc"],
    hdrs = ["egm_digital_io_backend.h"],
    copts = [
        "-fexceptions",
    ],
    features = ["-use_header_modules"],  # Incompatible with -fexceptions.
    deps = [
        ":digital_io_backend",
        ":digital_io_types",
        ":egm_io_handshake",
        ":egm_rapid_data_channel",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:realtime_status",
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//third_party/abb_hardware_module/abb_hwm:abb_elog",
        "//third_party/abb_hardware_module/abb_hwm:rws_client",
        "//third_party/abb_hardware_module/abb_hwm/rapid:egm_io_rapid_modules",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
    ],
)

cc_library(
    name = "egm_io_handshake",
    srcs = ["egm_io_handshake.cc"],
    hdrs = ["egm_io_handshake.h"],
    deps = [
        ":digital_io_types",
        ":egm_rapid_data_channel",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
    ],
)

cc_library(
    name = "io_timing_log",
    srcs = ["io_timing_log.cc"],
    hdrs = ["io_timing_log.h"],
    deps = [
        ":digital_io_types",
        "//intrinsic_control/intrinsic/icon/testing:realtime_annotations",
        "//intrinsic_control/intrinsic/icon/utils:core_time",
        "//intrinsic_control/intrinsic/icon/utils:log",
        "//intrinsic_control/intrinsic/icon/utils:time",
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
    ],
)
