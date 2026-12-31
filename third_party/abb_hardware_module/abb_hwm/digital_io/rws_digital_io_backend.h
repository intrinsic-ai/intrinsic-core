#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_DIGITAL_IO_BACKEND_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_DIGITAL_IO_BACKEND_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/async_buffer.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/util/thread/thread.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_backend.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"

namespace abb_hardware_module {

// Exchanges digital signal values with the controller over RWS, from a
// non-realtime worker thread with its own RWS session.
//
// Outputs: the first command after Start is taken as the baseline and nothing
// is written for it. Afterwards, only outputs whose commanded value changed
// are written (last command wins); outputs are never re-written because
// their actual value differs.
// Inputs and actual output values: read once on connection, then updated from
// RWS subscription events.
// The realtime methods only exchange data with the worker through lock-free
// buffers.
class RwsDigitalIoBackend final : public DigitalIoBackend {
 public:
  using ConnectFunction =
      std::function<absl::StatusOr<std::unique_ptr<RwsSignalApi>>()>;

  struct Options {
    // Maximum time the worker waits for input events before it checks for a
    // new output command.
    absl::Duration command_poll_interval = absl::Milliseconds(2);
    // Time the worker waits before reconnecting after an error.
    absl::Duration retry_delay = absl::Seconds(1);
    // Interval at which all signals are read again, in case a subscription
    // event was lost.
    absl::Duration full_read_interval = absl::Seconds(5);
  };

  // `connect` opens a new RWS session; it is called again after errors.
  explicit RwsDigitalIoBackend(ConnectFunction connect)
      : RwsDigitalIoBackend(std::move(connect), Options()) {}
  RwsDigitalIoBackend(ConnectFunction connect, Options options)
      : connect_(std::move(connect)), options_(options) {}
  ~RwsDigitalIoBackend() override;

  absl::Status PrepareController(const DigitalIoSignals& signals) override;
  absl::Status Start() override;
  absl::Status Stop() override;

  intrinsic::icon::RealtimeStatus ReadInputs(DigitalIoState& state) override;
  intrinsic::icon::RealtimeStatus WriteOutputs(
      const DigitalOutputCommand& cmd) override;

  // One iteration of the worker loop: connect if needed, write changed
  // outputs, wait for input events, publish the state. Called repeatedly by the
  // worker thread between Start and Stop. Exposed for tests, which call it
  // instead of Start; must not be called while the worker thread runs.
  void RunOnce() INTRINSIC_NON_REALTIME_ONLY;

 private:
  struct CommandSlot {
    DigitalOutputCommand command;
    // False until WriteOutputs was called.
    bool valid = false;
  };
  struct SignalIndex {
    bool is_output = false;
    size_t index = 0;
  };

  absl::Status Connect() INTRINSIC_NON_REALTIME_ONLY;
  // Reads the values of all signals, and marks them as valid.
  absl::Status ReadAllSignals() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status Exchange() INTRINSIC_NON_REALTIME_ONLY;
  absl::Status WriteChangedOutputs() INTRINSIC_NON_REALTIME_ONLY;
  // Ends the session and marks the values as invalid.
  void Disconnect() INTRINSIC_NON_REALTIME_ONLY;
  void PublishState() INTRINSIC_NON_REALTIME_ONLY;

  const ConnectFunction connect_;
  const Options options_;
  DigitalIoSignals signals_;
  absl::flat_hash_map<std::string, SignalIndex> signal_indices_;

  // Realtime thread to worker, and worker to realtime thread.
  intrinsic::AsyncBuffer<CommandSlot> commands_;
  intrinsic::AsyncBuffer<DigitalIoState> states_;

  intrinsic::Thread worker_thread_;
  // Worker state, only used by the worker thread while it runs.
  std::unique_ptr<RwsSignalApi> api_;
  // Output values as last commanded to the controller, std::nullopt until the
  // baseline command after Start was received.
  std::optional<DigitalSignalBits> applied_outputs_;
  DigitalIoState state_;
  absl::Time last_full_read_ = absl::InfinitePast();
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_DIGITAL_IO_BACKEND_H_
