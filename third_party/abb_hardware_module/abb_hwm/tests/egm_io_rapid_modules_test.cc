#include "third_party/abb_hardware_module/abb_hwm/rapid/egm_io_rapid_modules.h"

#include <gtest/gtest.h>

#include <string>

#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_digital_io_backend.h"

namespace abb_hardware_module {
namespace {

TEST(EgmIoRapidModulesTest, VersionsMatchTheBackend) {
  const std::string version = absl::StrCat("\"", kEgmIoRapidVersion, "\"");
  EXPECT_TRUE(absl::StrContains(
      kTRobEgmIoModule,
      absl::StrCat("CONST string EGM_IO_VERSION := ", version, ";")));
  EXPECT_TRUE(absl::StrContains(
      kTRobEgmModule,
      absl::StrCat("CONST string EGM_PATCH_VERSION := ", version, ";")));
}

TEST(EgmIoRapidModulesTest, ModulesAreEmbeddedCompletely) {
  EXPECT_TRUE(absl::StartsWith(kTRobEgmIoModule, "MODULE TRobEgmIo\n"));
  EXPECT_TRUE(absl::StartsWith(kTRobEgmModule, "MODULE TRobEGM\n"));
  EXPECT_TRUE(absl::EndsWith(kTRobEgmIoModule, "ENDMODULE\n"));
  EXPECT_TRUE(absl::EndsWith(kTRobEgmModule, "ENDMODULE\n"));
}

}  // namespace
}  // namespace abb_hardware_module
