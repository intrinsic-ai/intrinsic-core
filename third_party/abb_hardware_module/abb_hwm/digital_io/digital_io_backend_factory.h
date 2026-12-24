#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_FACTORY_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_FACTORY_H_

#include <memory>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

// Creates the backend for the transport selected in `config`, which must have
// passed ValidateDigitalIoConfig. The backend may keep references to
// `egm_channel` and `rws_client`, both owned by the hardware module, which must
// outlive it.
//
// `rws_client` is created lazily by the module in PrepareForMotion, so it may
// still be null here. It is non-null whenever the backend's PrepareController,
// Start or Stop is called. `robot_controller_ip` and `rws_port` allow a backend
// to open its own RWS connection.
absl::StatusOr<std::unique_ptr<DigitalIoBackend>> MakeDigitalIoBackend(
    const ::intrinsic_proto::icon::DigitalIoConfig& config,
    absl::string_view robot_controller_ip, int rws_port,
    EgmRapidDataChannel& egm_channel,
    const std::unique_ptr<RwsClient>& rws_client) INTRINSIC_NON_REALTIME_ONLY;

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_FACTORY_H_
