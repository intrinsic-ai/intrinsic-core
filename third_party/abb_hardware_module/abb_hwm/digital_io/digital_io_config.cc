#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_config.h"

#include <string>

#include "absl/container/flat_hash_set.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"

namespace abb_hardware_module {

using ::intrinsic_proto::icon::DigitalIoConfig;

bool HasDigitalIoSignals(const DigitalIoConfig& config) {
  return config.input_signals_size() > 0 || config.output_signals_size() > 0;
}

absl::Status ValidateDigitalIoConfig(const DigitalIoConfig& config) {
  if (config.transport() != DigitalIoConfig::RWS &&
      config.transport() != DigitalIoConfig::EGM) {
    return absl::InvalidArgumentError(
        "digital_io: transport must be set to RWS or EGM.");
  }
  const int num_signals =
      config.input_signals_size() + config.output_signals_size();
  if (num_signals > kMaxDigitalSignals) {
    return absl::InvalidArgumentError(absl::StrCat(
        "digital_io: ", num_signals, " signals configured, at most ",
        kMaxDigitalSignals, " input and output signals are supported."));
  }
  absl::flat_hash_set<std::string> names;
  for (const auto* signals :
       {&config.input_signals(), &config.output_signals()}) {
    for (const std::string& name : *signals) {
      if (name.empty()) {
        return absl::InvalidArgumentError(
            "digital_io: signal names must not be empty.");
      }
      if (!names.insert(name).second) {
        return absl::InvalidArgumentError(absl::StrCat(
            "digital_io: signal '", name, "' is configured more than once."));
      }
    }
  }
  return absl::OkStatus();
}

DigitalIoSignals GetDigitalIoSignals(const DigitalIoConfig& config) {
  return DigitalIoSignals{
      .inputs = {config.input_signals().begin(), config.input_signals().end()},
      .outputs = {config.output_signals().begin(),
                  config.output_signals().end()},
  };
}

}  // namespace abb_hardware_module
