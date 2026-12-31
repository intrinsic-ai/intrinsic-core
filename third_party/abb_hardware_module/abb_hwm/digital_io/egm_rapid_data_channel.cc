#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"

#include <optional>

#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

void EgmRapidDataChannel::OnReceived(const egm_data::EgmRobot& egm_robot) {
  from_robot_ = egm_robot.RAPIDfromRobot;
}

void EgmRapidDataChannel::FillReply(egm_data::EgmSensor& egm_sensor) {
  if (to_robot_written_) {
    egm_sensor.RAPIDtoRobot = to_robot_;
  } else {
    egm_sensor.RAPIDtoRobot = std::nullopt;
  }
  to_robot_written_ = false;
}

const egm_data::EgmRAPIDdata* EgmRapidDataChannel::from_robot() const {
  return from_robot_.has_value() ? &*from_robot_ : nullptr;
}

egm_data::EgmRAPIDdata& EgmRapidDataChannel::to_robot() {
  to_robot_written_ = true;
  return to_robot_;
}

}  // namespace abb_hardware_module
