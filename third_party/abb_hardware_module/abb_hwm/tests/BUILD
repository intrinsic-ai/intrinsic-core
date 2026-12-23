load("//bazel:cc_macros.bzl", "cc_test")

package(
    default_applicable_licenses = ["//third_party/abb_hardware_module:license"],
    default_visibility = ["//visibility:public"],
)

cc_test(
    name = "rws_egm_utils_test",
    srcs = ["rws_egm_utils_test.cc"],
    copts = [
        "-fexceptions",
    ],
    features = ["-use_header_modules"],  # Incompatible with -fexceptions.
    deps = [
        "//third_party/abb_hardware_module/abb_hwm:abb_config_cc_proto",
        "//third_party/abb_hardware_module/abb_hwm:rws_egm_utils",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings:str_format",
        "@com_google_googletest//:gtest_main",
        "@com_google_protobuf//:protobuf",
    ],
)

cc_test(
    name = "egm_serialization_test",
    srcs = ["egm_serialization_test.cc"],
    deps = [
        "//third_party/abb_egm:egm_cc_proto",
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
        "@abseil-cpp//absl/strings",
        "@com_google_googletest//:gtest_main",
        "@com_google_protobuf//:protobuf",
    ],
)

cc_test(
    name = "egm_server_test",
    srcs = ["egm_server_test.cc"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/thread:thread_options",
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
        "//third_party/abb_hardware_module/abb_hwm:egm_server",
        "//third_party/abb_hardware_module/abb_hwm:udp_server",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings:string_view",
        "@com_google_googletest//:gtest_main",
        "@com_google_protobuf//:protobuf",
    ],
)

cc_test(
    name = "abb_elog_test",
    srcs = ["abb_elog_test.cc"],
    deps = [
        "//intrinsic_sdk/intrinsic/util/status:status_macros",
        "//third_party/abb_hardware_module/abb_hwm:abb_elog",
        "@abseil-cpp//absl/strings:string_view",
        "@com_github_nlohmann_json//:json",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_test(
    name = "egm_rapid_data_channel_test",
    srcs = ["egm_rapid_data_channel_test.cc"],
    deps = [
        "//third_party/abb_hardware_module/abb_hwm:egm_serialization",
        "//third_party/abb_hardware_module/abb_hwm/digital_io:egm_rapid_data_channel",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_test(
    name = "digital_io_config_test",
    srcs = ["digital_io_config_test.cc"],
    deps = [
        "//third_party/abb_hardware_module/abb_hwm:abb_config_cc_proto",
        "//third_party/abb_hardware_module/abb_hwm/digital_io:digital_io_config",
        "//third_party/abb_hardware_module/abb_hwm/digital_io:digital_io_types",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/strings",
        "@abseil-cpp//absl/strings:string_view",
        "@com_google_googletest//:gtest_main",
        "@com_google_protobuf//:protobuf",
    ],
)

cc_test(
    name = "rws_digital_io_backend_test",
    srcs = ["rws_digital_io_backend_test.cc"],
    deps = [
        "//third_party/abb_hardware_module/abb_hwm/digital_io:digital_io_types",
        "//third_party/abb_hardware_module/abb_hwm/digital_io:rws_digital_io_backend",
        "//third_party/abb_hardware_module/abb_hwm/digital_io:rws_signal_api",
        "@abseil-cpp//absl/container:flat_hash_map",
        "@abseil-cpp//absl/status",
        "@abseil-cpp//absl/status:statusor",
        "@abseil-cpp//absl/strings:string_view",
        "@abseil-cpp//absl/time",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_test(
    name = "rws_signal_api_test",
    srcs = ["rws_signal_api_test.cc"],
    deps = [
        "//third_party/abb_hardware_module/abb_hwm/digital_io:rws_signal_api",
        "@com_google_googletest//:gtest_main",
    ],
)
