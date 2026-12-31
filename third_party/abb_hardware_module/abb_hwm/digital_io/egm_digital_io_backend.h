#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_DIGITAL_IO_BACKEND_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_DIGITAL_IO_BACKEND_H_

#include <atomic>
#include <memory>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_io_handshake.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

// Version of the RAPID modules in abb/abb_hwm/rapid (EGM_IO_VERSION in
// TRobEgmIo, EGM_PATCH_VERSION in TRobEGM). Increment it together with both
// constants whenever either module changes, so that controllers with an older
// version get the new modules.
inline constexpr absl::string_view kEgmIoRapidVersion = "4";

// Exchanges digital signal values with the controller through the EGM RAPID
// data channel, synchronized with the EGM messages (protocol: EgmIoHandshake).
// The RAPID side is the TRobEgmIo module, run by a patched TRobEGM module of
// the StateMachine Add-In; PrepareController loads both onto the controller.
//
// The first frame after the RAPID program started is the baseline: RAPID
// applies no outputs for it. Afterwards, RAPID sets only outputs whose commanded
// value changed (last command wins).
class EgmDigitalIoBackend final : public DigitalIoBackend {
 public:
  // `channel` and `rws_client` are owned by the hardware module and must
  // outlive the backend. `rws_client` must be non-null when PrepareController
  // is called.
  EgmDigitalIoBackend(EgmRapidDataChannel& channel,
                      const std::unique_ptr<RwsClient>& rws_client,
                      EgmIoHandshake::Options options)
      : rws_client_(rws_client), handshake_(channel, options) {}

  // Checks the EGM_IO_TRIG signal, loads the RAPID modules unless the loaded
  // ones have the expected version, and writes the signal names to the RAPID
  // module.
  absl::Status PrepareController(const DigitalIoSignals& signals) override;
  absl::Status Start() override;
  absl::Status Stop() override;

  intrinsic::icon::RealtimeStatus ReadInputs(DigitalIoState& state) override;
  intrinsic::icon::RealtimeStatus WriteOutputs(
      const DigitalOutputCommand& cmd) override;

 private:
  // Loads both RAPID modules and checks the event log for errors.
  absl::Status LoadRapidModules() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WriteSignalNames(const DigitalIoSignals& signals)
      INTRINSIC_NON_REALTIME_ONLY;

  // Returns true between Start and Stop. Resets the handshake on the first
  // call after Start.
  bool IsActive() INTRINSIC_CHECK_REALTIME_SAFE;

  const std::unique_ptr<RwsClient>& rws_client_;

  // Set in PrepareController, read by the realtime methods while active.
  int num_inputs_ = 0;
  int num_outputs_ = 0;

  // Written by Start/Stop, read by the realtime methods.
  std::atomic<bool> active_ = false;
  std::atomic<bool> reset_requested_ = false;

  // Only used by the realtime methods.
  EgmIoHandshake handshake_;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_DIGITAL_IO_BACKEND_H_
