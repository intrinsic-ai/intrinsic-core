#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_IO_HANDSHAKE_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_IO_HANDSHAKE_H_

#include <cstdint>

#include "intrinsic/icon/testing/realtime_annotations.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"

namespace abb_hardware_module {

// The platform side of the digital IO protocol over the EGM RAPID data channel.
// The controller side is the RAPID module TRobEgmIo.
//
// Frames to the controller (RAPIDtoRobot.dnum), one per output change or input
// refresh:
//   [seq, n_out, out_1 .. out_n, seq]
// RAPIDtoRobot.digVal is flipped once per new frame; it triggers the RAPID IO
// loop. Reports from the controller (RAPIDfromRobot.dnum):
//   [ack_seq, n_in, in_1 .. in_m, n_out, actual out_1 .. out_n]
//
// At most one frame is in flight: a new frame is sent once the previous one was
// acknowledged (ack_seq == seq), so output changes coalesce and the latest
// command wins. A frame that is not acknowledged within the ack timeout is sent
// again with a new seq. Without output changes, a frame is sent every input
// refresh period, so that RAPID reports the inputs.
//
// Time is counted in control cycles: ReadInputs and WriteOutputs must be called
// once per cycle each. All methods are realtime safe.
class EgmIoHandshake {
 public:
  struct Options {
    // Control cycles after which an unacknowledged frame is sent again.
    int ack_timeout_cycles = 50;
    // Control cycles after which a new frame is sent to refresh the inputs, if
    // no output changed.
    int input_refresh_cycles = 5;
  };

  // `channel` must outlive the handshake.
  EgmIoHandshake(EgmRapidDataChannel& channel, Options options)
      : channel_(channel), options_(options) {}

  // Starts over with the given number of signals: nothing in flight, the
  // reported state invalid, and a new frame sent on the next WriteOutputs.
  // Sequence numbers continue, so that an acknowledgement of an earlier frame
  // is never taken for a new one.
  void Reset(int num_inputs, int num_outputs) INTRINSIC_CHECK_REALTIME_SAFE;

  // Evaluates the controller's report of this cycle, if any, and updates
  // `state` with the latest values.
  void ReadInputs(DigitalIoState& state) INTRINSIC_CHECK_REALTIME_SAFE;
  // Sends a new frame if one is due, and the current frame in any case.
  void WriteOutputs(const DigitalOutputCommand& cmd)
      INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  void SendFrame(const DigitalOutputCommand& cmd) INTRINSIC_CHECK_REALTIME_SAFE;

  EgmRapidDataChannel& channel_;
  const Options options_;
  int num_inputs_ = 0;
  int num_outputs_ = 0;

  // Sequence number of the last frame sent. 0 is never sent.
  uint32_t seq_ = 0;
  // Generation of the command in the last frame sent.
  uint32_t sent_generation_ = 0;
  bool in_flight_ = false;
  // Control cycles since the last frame was sent.
  int cycles_since_send_ = 0;
  DigitalIoState state_;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_IO_HANDSHAKE_H_
