#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_config.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "google/protobuf/text_format.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"

namespace abb_hardware_module {
namespace {

using ::intrinsic_proto::icon::DigitalIoConfig;
using ::testing::ElementsAre;
using ::testing::HasSubstr;

DigitalIoConfig ParseConfig(absl::string_view text) {
  DigitalIoConfig config;
  EXPECT_TRUE(google::protobuf::TextFormat::ParseFromString(text, &config));
  return config;
}

TEST(DigitalIoConfigTest, NoSignalsMeansDisabled) {
  EXPECT_FALSE(HasDigitalIoSignals(DigitalIoConfig()));
  EXPECT_FALSE(HasDigitalIoSignals(ParseConfig("transport: RWS")));
  EXPECT_TRUE(HasDigitalIoSignals(ParseConfig("input_signals: 'DI1'")));
  EXPECT_TRUE(HasDigitalIoSignals(ParseConfig("output_signals: 'DO1'")));
}

TEST(DigitalIoConfigTest, ValidConfig) {
  const DigitalIoConfig config = ParseConfig(R"pb(
    transport: EGM
    input_signals: "DI1"
    input_signals: "DI2"
    output_signals: "DO1"
  )pb");
  EXPECT_TRUE(ValidateDigitalIoConfig(config).ok());

  const DigitalIoSignals signals = GetDigitalIoSignals(config);
  EXPECT_THAT(signals.inputs, ElementsAre("DI1", "DI2"));
  EXPECT_THAT(signals.outputs, ElementsAre("DO1"));
}

TEST(DigitalIoConfigTest, TransportMustBeSet) {
  const absl::Status status =
      ValidateDigitalIoConfig(ParseConfig("input_signals: 'DI1'"));
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_THAT(status.message(), HasSubstr("transport"));
}

TEST(DigitalIoConfigTest, EmptySignalNameIsRejected) {
  const absl::Status status = ValidateDigitalIoConfig(
      ParseConfig("transport: RWS output_signals: ''"));
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_THAT(status.message(), HasSubstr("empty"));
}

TEST(DigitalIoConfigTest, DuplicateSignalNameIsRejected) {
  const absl::Status status = ValidateDigitalIoConfig(ParseConfig(
      "transport: RWS input_signals: 'SIG1' output_signals: 'SIG1'"));
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_THAT(status.message(), HasSubstr("'SIG1'"));
}

TEST(DigitalIoConfigTest, SignalCountIsLimited) {
  DigitalIoConfig config = ParseConfig("transport: EGM");
  for (int i = 0; i < kMaxDigitalSignals; ++i) {
    if (i % 2 == 0) {
      config.add_input_signals(absl::StrCat("DI", i));
    } else {
      config.add_output_signals(absl::StrCat("DO", i));
    }
  }
  EXPECT_TRUE(ValidateDigitalIoConfig(config).ok());

  config.add_output_signals("ONE_TOO_MANY");
  const absl::Status status = ValidateDigitalIoConfig(config);
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_THAT(status.message(), HasSubstr("at most 37"));
}

}  // namespace
}  // namespace abb_hardware_module
