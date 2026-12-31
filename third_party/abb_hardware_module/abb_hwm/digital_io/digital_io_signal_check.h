#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_SIGNAL_CHECK_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_SIGNAL_CHECK_H_

#include "absl/status/status.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

// Checks that the configured signals exist on the controller: inputs must be
// digital inputs (DI) and outputs digital outputs (DO). If
// `require_remote_write_outputs` is true, outputs must also have access level
// "All", which is required for remote writes in AUTO mode. Returns
// FailedPreconditionError naming the signal and the problem otherwise.
absl::Status ValidateDigitalIoSignals(RwsClient& rws_client,
                                      const DigitalIoSignals& signals,
                                      bool require_remote_write_outputs)
    INTRINSIC_NON_REALTIME_ONLY;

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_SIGNAL_CHECK_H_
