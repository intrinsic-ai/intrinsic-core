#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_CONFIG_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_CONFIG_H_

#include "absl/status/status.h"
#include "third_party/abb_hardware_module/abb_hwm/abb_config.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"

namespace abb_hardware_module {

// Returns true if `config` lists at least one signal. Digital IO is disabled
// otherwise, and the rest of the config is ignored.
bool HasDigitalIoSignals(
    const ::intrinsic_proto::icon::DigitalIoConfig& config);

// Validates a digital IO config that has signals: the transport must be set,
// signal names must be non-empty and unique across inputs and outputs, and the
// total number of signals must not exceed kMaxDigitalSignals. Returns
// InvalidArgumentError otherwise.
absl::Status ValidateDigitalIoConfig(
    const ::intrinsic_proto::icon::DigitalIoConfig& config);

// Returns the signal names of `config`, in interface order.
DigitalIoSignals GetDigitalIoSignals(
    const ::intrinsic_proto::icon::DigitalIoConfig& config);

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_CONFIG_H_
