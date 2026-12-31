#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_SIGNAL_API_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_SIGNAL_API_H_

#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "intrinsic/icon/testing/realtime_annotations.h"

namespace abb_hardware_module {

// A new value of a subscribed signal.
struct RwsSignalEvent {
  std::string name;
  bool value = false;
};

// The digital signal operations of one RWS session, as needed by the RWS
// digital IO backend. Destroying the object deletes the subscription and ends
// the session.
class RwsSignalApi {
 public:
  virtual ~RwsSignalApi() = default;

  virtual absl::StatusOr<bool> GetSignal(absl::string_view name)
      INTRINSIC_NON_REALTIME_ONLY = 0;
  virtual absl::Status SetSignal(absl::string_view name,
                                 bool value) INTRINSIC_NON_REALTIME_ONLY = 0;
  // Subscribes to value changes of the signals `names`. Must be called at most
  // once.
  virtual absl::Status Subscribe(const std::vector<std::string>& names)
      INTRINSIC_NON_REALTIME_ONLY = 0;
  // Waits up to `timeout` for value changes of the subscribed signals. Returns
  // an empty list if there were none.
  virtual absl::StatusOr<std::vector<RwsSignalEvent>> WaitForEvents(
      absl::Duration timeout) INTRINSIC_NON_REALTIME_ONLY = 0;
};

// Opens an RWS session to the controller at `ip`:`port`.
absl::StatusOr<std::unique_ptr<RwsSignalApi>> ConnectRwsSignalApi(
    absl::string_view ip, int port) INTRINSIC_NON_REALTIME_ONLY;

// Parses the signal state events in an RWS 2.0 subscription message.
std::vector<RwsSignalEvent> ParseSignalStateEvents(absl::string_view message)
    INTRINSIC_NON_REALTIME_ONLY;

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_RWS_SIGNAL_API_H_
