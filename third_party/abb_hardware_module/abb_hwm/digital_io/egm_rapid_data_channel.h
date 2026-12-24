#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_RAPID_DATA_CHANNEL_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_RAPID_DATA_CHANNEL_H_

#include <optional>

#include "intrinsic/icon/testing/realtime_annotations.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {

// Carries the EGM RAPID data (`RAPIDfromRobot` / `RAPIDtoRobot`) between the
// EGM messages handled by the hardware module and a user of the channel, such
// as the EGM digital IO backend.
//
// The module calls OnReceived with every EgmRobot message and FillReply with
// every EgmSensor message before it is sent. `RAPIDtoRobot` is only sent in
// cycles in which the user wrote to `to_robot()`; otherwise it is left absent.
// All methods are realtime safe.
class EgmRapidDataChannel {
 public:
  // Stores the `RAPIDfromRobot` data of `egm_robot`, or marks it absent.
  void OnReceived(const egm_data::EgmRobot& egm_robot)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // Sets `RAPIDtoRobot` of `egm_sensor` to the data written to `to_robot()`
  // since the last call, or resets it if nothing was written.
  void FillReply(egm_data::EgmSensor& egm_sensor)
      INTRINSIC_CHECK_REALTIME_SAFE;

  // The `RAPIDfromRobot` data of the last received message, or nullptr if it
  // had none.
  const egm_data::EgmRAPIDdata* from_robot() const
      INTRINSIC_CHECK_REALTIME_SAFE;

  // The data to send with the next reply. Calling this marks the data as
  // written for the current cycle. The data persists across cycles.
  egm_data::EgmRAPIDdata& to_robot() INTRINSIC_CHECK_REALTIME_SAFE;

 private:
  std::optional<egm_data::EgmRAPIDdata> from_robot_;
  egm_data::EgmRAPIDdata to_robot_;
  bool to_robot_written_ = false;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_EGM_RAPID_DATA_CHANNEL_H_
