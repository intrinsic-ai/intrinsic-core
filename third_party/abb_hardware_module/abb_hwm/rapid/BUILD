load("//bazel:cc_macros.bzl", "cc_library")

package(
    default_applicable_licenses = ["//third_party/abb_hardware_module:license"],
    default_visibility = ["//visibility:public"],
)

# RAPID modules for digital IO over the EGM RAPID data channel, loaded onto the
# controller by the EGM digital IO backend.
exports_files([
    "TRobEGM.mod",
    "TRobEgmIo.mod",
])

# Embeds the module texts as string constants. The modules must not contain the
# raw string delimiter ")rapid".
genrule(
    name = "egm_io_rapid_modules_header",
    srcs = [
        "TRobEGM.mod",
        "TRobEgmIo.mod",
    ],
    outs = ["egm_io_rapid_modules.h"],
    cmd = """
for f in $(SRCS); do
  if grep -q ')rapid' "$$f"; then echo "$$f contains )rapid" >&2; exit 1; fi
done
{
  echo '// Generated from TRobEGM.mod and TRobEgmIo.mod, do not edit.'
  echo '#ifndef ABB_HARDWARE_MODULE_ABB_HWM_RAPID_EGM_IO_RAPID_MODULES_H_'
  echo '#define ABB_HARDWARE_MODULE_ABB_HWM_RAPID_EGM_IO_RAPID_MODULES_H_'
  echo 'namespace abb_hardware_module {'
  printf '%s' 'inline constexpr char kTRobEgmModule[] = R"rapid('
  cat $(location TRobEGM.mod)
  echo ')rapid";'
  printf '%s' 'inline constexpr char kTRobEgmIoModule[] = R"rapid('
  cat $(location TRobEgmIo.mod)
  echo ')rapid";'
  echo '}  // namespace abb_hardware_module'
  echo '#endif  // ABB_HARDWARE_MODULE_ABB_HWM_RAPID_EGM_IO_RAPID_MODULES_H_'
} > $@
""",
)

cc_library(
    name = "egm_io_rapid_modules",
    hdrs = [":egm_io_rapid_modules_header"],
)
