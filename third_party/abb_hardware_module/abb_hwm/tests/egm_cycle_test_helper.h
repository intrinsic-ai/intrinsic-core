#ifndef ABB_HARDWARE_MODULE_ABB_HWM_TESTS_EGM_CYCLE_TEST_HELPER_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_TESTS_EGM_CYCLE_TEST_HELPER_H_

#include <cstddef>
#include <optional>
#include <vector>

#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

// RAPIDtoRobot as sent in one cycle.
struct Frame {
  std::vector<double> dnum;
  bool dig_val = false;
};

// Runs one control cycle like the hardware module: receives an EgmRobot
// message with `report` as RAPIDfromRobot.dnum (none if std::nullopt), calls
// `read` and `write`, and returns the RAPIDtoRobot data of the reply, or
// std::nullopt if it has none.
template <typename Read, typename Write>
std::optional<Frame> RunCycle(EgmRapidDataChannel& channel,
                              const std::optional<std::vector<double>>& report,
                              Read read, Write write) {
  egm_data::EgmRobot egm_robot;
  if (report.has_value()) {
    egm_robot.RAPIDfromRobot.emplace();
    egm_robot.RAPIDfromRobot->dnum.resize(report->size());
    for (size_t i = 0; i < report->size(); ++i) {
      egm_robot.RAPIDfromRobot->dnum(i) = (*report)[i];
    }
  }
  channel.OnReceived(egm_robot);
  read();
  write();
  egm_data::EgmSensor egm_sensor;
  channel.FillReply(egm_sensor);
  if (!egm_sensor.RAPIDtoRobot.has_value()) {
    return std::nullopt;
  }
  Frame frame{.dig_val = egm_sensor.RAPIDtoRobot->digVal.value_or(false)};
  for (int i = 0; i < egm_sensor.RAPIDtoRobot->dnum.size(); ++i) {
    frame.dnum.push_back(egm_sensor.RAPIDtoRobot->dnum(i));
  }
  return frame;
}

// A controller report for one input and two outputs.
inline std::vector<double> Report(double ack, double input, double out_1,
                                  double out_2) {
  return {ack, 1, input, 2, out_1, out_2};
}

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_TESTS_EGM_CYCLE_TEST_HELPER_H_
