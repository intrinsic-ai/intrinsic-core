// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_INTERFACE_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_INTERFACE_H_

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client.h"
#include "intrinsic/icon/testing/realtime_annotations.h"
#include "intrinsic/icon/utils/realtime_status.h"

namespace fanuc {

// Pure abstract interface class for managing digital and analog inputs and
// outputs on FANUC controllers.
//
// The interface is responsible for updating the I/Os, which is performed
// differently depending on the motion state:
// - When motion is disabled, the UDP streaming interface is not running.
//   Therefore I/Os are read and written using OPC UA in a non-realtime
//   monitoring loop.
// - When motion is enabled, I/Os are exchanged directly over the realtime
//   Stream Motion UDP packets. The exact mechanism of the latter depends on the
//   active Stream Motion protocol implementation (e.g., cycling through I/O
//   blocks in the legacy strict protocol vs. exchanging configured registers in
//   the auto-clamping protocol).
class AdioManagerInterface {
 public:
  virtual ~AdioManagerInterface() = default;

  // Updates all configured digital input blocks using the `opcua_client` and
  // writes the data to the shared memory buffer of the digital input blocks
  // that is read from `ReadInputs()`. This function is **not** realtime safe.
  virtual absl::Status UpdateInputsNonRealtime(FanucOpcuaClient& opcua_client)
      INTRINSIC_NON_REALTIME_ONLY = 0;

  // Reads the inputs from the buffer filled by `UpdateInputsNonRealtime()` via
  // the OPCUA client and updates the digital input status in the shared memory.
  // If no new data is available, this function does nothing and returns OK.
  virtual intrinsic::icon::RealtimeStatus ReadInputsFromOpcuaBuffer()
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Updates the last update time of all I/O blocks. This is necessary when
  // enabling motion since the I/O blocks are not updated until motion is
  // enabled.
  virtual void UpdateAllBlockTimestamps(absl::Time timestamp = absl::Now())
      INTRINSIC_CHECK_REALTIME_SAFE = 0;

  // Clears the current value of the OPC UA buffer.
  virtual void ClearOpcuaBuffer() INTRINSIC_CHECK_REALTIME_SAFE = 0;

 protected:
  AdioManagerInterface() = default;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_ADIO_MANAGER_INTERFACE_H_
