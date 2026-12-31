#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend_factory.h"

#include <memory>
#include <string>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

using ::intrinsic_proto::icon::DigitalIoConfig;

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
      return absl::UnimplementedError(
          "digital_io: EGM transport not implemented yet.");
    default:
      return absl::InvalidArgumentError(
          "digital_io: transport must be set to RWS or EGM.");
  }
}

}  // namespace abb_hardware_module
