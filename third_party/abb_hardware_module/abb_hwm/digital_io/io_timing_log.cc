#include "third_party/abb_hardware_module/abb_hwm/digital_io/io_timing_log.h"

#include <cstdint>
#include <optional>

#include "intrinsic/icon/utils/clock.h"
#include "intrinsic/icon/utils/duration.h"
#include "intrinsic/icon/utils/log.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

void IoTimingLog::OnCommand(const DigitalOutputCommand& command,
                            const egm_data::EgmRobot& latest) {
  LogChange("command", command.value[0], command_, latest);
}

void IoTimingLog::OnStatus(const egm_data::EgmRobot& robot,
                           const DigitalIoState& state) {
  if (robot.RAPIDfromRobot.has_value() &&
      robot.RAPIDfromRobot->digVal.has_value()) {
    LogChange("controller", *robot.RAPIDfromRobot->digVal, controller_output_,
              robot);
  }
  if (state.outputs_valid) {
    LogChange("output_reported", state.output_actual[0], output_reported_,
              robot);
  }
  if (state.inputs_valid) {
    LogChange("input_reported", state.inputs[0], input_reported_, robot);
  }
}

void IoTimingLog::LogChange(const char* event, bool value,
                            std::optional<bool>& last,
                            const egm_data::EgmRobot& robot) {
  const bool changed = last.has_value() && *last != value;
  last = value;
  if (!changed) return;

  const intrinsic::Clock::time_point now = intrinsic::Clock::Now();
  if (!start_.has_value()) start_ = now;
  const int64_t t_us = static_cast<int64_t>(
      intrinsic::ToDoubleNanoseconds(now - *start_) / 1000);
  uint32_t seqno = 0;
  uint32_t tm = 0;
  if (robot.header.has_value()) {
    seqno = robot.header->seqno.value_or(0);
    tm = robot.header->tm.value_or(0);
  }
  INTRINSIC_RT_LOG(INFO) << "IO timing: " << event << " value=" << value
                         << " seq=" << seqno << " tm=" << tm
                         << " t_us=" << t_us;
}

}  // namespace abb_hardware_module
