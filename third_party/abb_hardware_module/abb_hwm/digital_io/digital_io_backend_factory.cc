#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend_factory.h"

#include <algorithm>
#include <memory>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_io_handshake.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

using ::intrinsic_proto::icon::DigitalIoConfig;

namespace {

// The hardware module runs with a control period of 4 ms.
constexpr int kControlPeriodMs = 4;
constexpr int kDefaultAckTimeoutMs = 200;
constexpr int kDefaultInputRefreshMs = 20;

// Returns the number of control cycles that last at least `ms`, at least 1.
int ToCycles(int ms) {
  return std::max(1, (ms + kControlPeriodMs - 1) / kControlPeriodMs);
}

}  // namespace

absl::StatusOr<std::unique_ptr<DigitalIoBackend>> MakeDigitalIoBackend(
    const DigitalIoConfig& config, absl::string_view robot_controller_ip,
    int rws_port, EgmRapidDataChannel& egm_channel,
    const std::unique_ptr<RwsClient>& rws_client) {
  switch (config.transport()) {
    case DigitalIoConfig::RWS:
      // The backend opens its own RWS session, `rws_client` is not used.
      return std::make_unique<RwsDigitalIoBackend>(
          [ip = std::string(robot_controller_ip), rws_port]() {
            return ConnectRwsSignalApi(ip, rws_port);
          });
    case DigitalIoConfig::EGM:
      return std::make_unique<EgmDigitalIoBackend>(
          egm_channel, rws_client,
          EgmIoHandshake::Options{
              .ack_timeout_cycles = ToCycles(
                  config.has_ack_timeout_ms() ? config.ack_timeout_ms()
                                              : kDefaultAckTimeoutMs),
              .input_refresh_cycles = ToCycles(
                  config.has_input_refresh_ms() ? config.input_refresh_ms()
                                                : kDefaultInputRefreshMs),
          });
    default:
      return absl::InvalidArgumentError(
          "digital_io: transport must be set to RWS or EGM.");
  }
}

}  // namespace abb_hardware_module
