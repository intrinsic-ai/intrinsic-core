#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_H_

#include "absl/status/status.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"

namespace abb_hardware_module {

// Exchanges digital signal values with the robot controller. Implementations
// differ in the transport (RWS, EGM RAPID data channel); the interface is
// transport-neutral.
//
// Lifecycle: PrepareController, then Start, then ReadInputs/WriteOutputs once
// per control cycle, then Stop. PrepareController and Start are repeated on
// every PrepareForMotion (e.g. on ClearFaults), so all non-realtime methods
// must be safe to call repeatedly.
class DigitalIoBackend {
 public:
  virtual ~DigitalIoBackend() = default;

  // Prepares the controller for IO exchange. Called while RAPID is stopped and
  // edit mastership is held.
  virtual absl::Status PrepareController(const DigitalIoSignals& signals)
      INTRINSIC_NON_REALTIME_ONLY = 0;
  // Starts the IO exchange. Called once the controller program is running and
  // EGM is streaming.
  virtual absl::Status Start() INTRINSIC_NON_REALTIME_ONLY = 0;
  // Stops the IO exchange. Idempotent, also called from Shutdown.
  virtual absl::Status Stop() INTRINSIC_NON_REALTIME_ONLY = 0;

  // Called once per control cycle, after the cycle's controller data was
  // received. Updates `state` with the latest values known to the backend.
  virtual intrinsic::icon::RealtimeStatus ReadInputs(DigitalIoState& state)
      INTRINSIC_CHECK_REALTIME_SAFE = 0;
  // Called once per control cycle, before the reply to the controller is sent.
  virtual intrinsic::icon::RealtimeStatus WriteOutputs(
      const DigitalOutputCommand& cmd) INTRINSIC_CHECK_REALTIME_SAFE = 0;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_BACKEND_H_
