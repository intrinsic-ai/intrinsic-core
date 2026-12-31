#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_io_handshake.h"

#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

void EgmIoHandshake::Reset(int num_inputs, int num_outputs) {
  num_inputs_ = num_inputs;
  num_outputs_ = num_outputs;
  in_flight_ = false;
  // Send the first frame right away.
  cycles_since_send_ = options_.input_refresh_cycles;
  state_ = DigitalIoState();
}

void EgmIoHandshake::ReadInputs(DigitalIoState& state) {
  const egm_data::EgmRAPIDdata* from_robot = channel_.from_robot();
  if (from_robot != nullptr) {
    const egm_data::EgmRapidDnum& report = from_robot->dnum;
    const int m = num_inputs_;
    const int n = num_outputs_;
    // A report with a different layout is left over from a different config.
    if (report.size() >= 3 + m + n && report(1) == m && report(2 + m) == n) {
      for (int i = 0; i < m; ++i) {
        state_.inputs[i] = report(2 + i) > 0.5;
      }
      for (int i = 0; i < n; ++i) {
        state_.output_actual[i] = report(3 + m + i) > 0.5;
      }
      state_.inputs_valid = true;
      state_.outputs_valid = true;
    }
    // After a restart, reports may still acknowledge a frame of an earlier run,
    // so only an acknowledgement of the frame in flight counts.
    if (in_flight_ && report.size() > 0 &&
        report(0) == static_cast<double>(seq_)) {
      in_flight_ = false;
      state_.applied_generation = sent_generation_;
    }
  }
  state = state_;
}

void EgmIoHandshake::WriteOutputs(const DigitalOutputCommand& cmd) {
  ++cycles_since_send_;
  const bool send =
      in_flight_
          ? cycles_since_send_ >= options_.ack_timeout_cycles
          : cmd.generation != state_.applied_generation ||
                cycles_since_send_ >= options_.input_refresh_cycles;
  if (send) {
    SendFrame(cmd);
  }
  // The current frame and trigger level are sent in every cycle, so that they
  // do not depend on how EGM handles messages without RAPIDtoRobot.
  channel_.to_robot();
}

void EgmIoHandshake::SendFrame(const DigitalOutputCommand& cmd) {
  // 0 means "no frame" to RAPID.
  if (++seq_ == 0) {
    seq_ = 1;
  }
  const int n = num_outputs_;
  egm_data::EgmRAPIDdata& frame = channel_.to_robot();
  frame.dnum.resize(3 + n);
  frame.dnum(0) = seq_;
  frame.dnum(1) = n;
  for (int i = 0; i < n; ++i) {
    frame.dnum(2 + i) = cmd.value[i] ? 1.0 : 0.0;
  }
  frame.dnum(2 + n) = seq_;
  frame.digVal = !frame.digVal.value_or(false);
  sent_generation_ = cmd.generation;
  in_flight_ = true;
  cycles_since_send_ = 0;
}

}  // namespace abb_hardware_module
