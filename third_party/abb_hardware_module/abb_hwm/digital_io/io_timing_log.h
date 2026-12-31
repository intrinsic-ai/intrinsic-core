#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_IO_TIMING_LOG_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_IO_TIMING_LOG_H_

#include <optional>

#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/clock.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

// Logs the timing of digital IO changes, to measure IO latency in controller
// cycles. One log line per event, for the first output and the first input:
//   command          ICON commanded a new output value
//   controller       the output changed on the controller (needs a TRobEGM
//                    that samples it into EgmRobot.RAPIDfromRobot.digVal)
//   output_reported  the module reports the new actual output value
//   input_reported   the module reports a new input value
// Each line has the newest EgmRobot's sequence number and controller send time
// (header.tm, ms), and the time since the first event [us], so a script can
// pair the events and count the controller cycles between them.
class IoTimingLog {
 public:
  // Call after reading ICON's output command.
  void OnCommand(const DigitalOutputCommand& command,
                 const egm_data::EgmRobot& latest)
      INTRINSIC_CHECK_REALTIME_SAFE;
  // Call after reading the controller's IO state.
  void OnStatus(const egm_data::EgmRobot& robot, const DigitalIoState& state)
      INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  // Updates `last` and logs `event` if `value` changed; the first value is
  // only recorded.
  void LogChange(const char* event, bool value, std::optional<bool>& last,
                 const egm_data::EgmRobot& robot) INTRINSIC_CHECK_REALTIME_SAFE;

  std::optional<intrinsic::Clock::time_point> start_;
  std::optional<bool> command_;
  std::optional<bool> controller_output_;
  std::optional<bool> output_reported_;
  std::optional<bool> input_reported_;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_IO_TIMING_LOG_H_
