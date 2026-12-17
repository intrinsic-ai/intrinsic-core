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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_H_

#include <sys/types.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/hardware/opcua/opcua_client.h"
#include "intrinsic/hardware/opcua/opcua_read_request.h"
#include "intrinsic/hardware/opcua/opcua_read_response.h"
#include "intrinsic/hardware/opcua/opcua_write_request.h"
#include "intrinsic/hardware/opcua/opcua_write_response.h"
#include "intrinsic/icon/hardware_modules/fanuc/opcua_client_utils.h"
#include "intrinsic/icon/proto/safety_status.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/world/robot_payload/robot_payload.h"
#include "intrinsic/world/robot_payload/robot_payload_base.h"

namespace fanuc {

class FanucOpcuaClient final {
 public:
  // Creates a FanucOpcuaClient.
  // `controller_ip` is the IP address of the FANUC controller PC.
  // `opcua_command_delay` is the delay inserted after most OPC-UA command
  // (e.g. payload change or clearing faults, *not* robot control) since the
  // result of the commands cannot be read.
  // `payload_index` is the one-based index of the payload to use for
  // setting/reading the payload.
  // `system_variable_mappings` are the system variable mappings to read/write
  // System Variables from/to the robot controller.
  static absl::StatusOr<FanucOpcuaClient> Create(
      const std::string& controller_ip, absl::Duration opcua_command_delay,
      FanucIndex payload_index,
      const SystemVariableMappings& system_variable_mappings,
      FanucControlBoxVersion control_box_version,
      uint16_t port = kOpcuaDefaultPort);

  ~FanucOpcuaClient() = default;

  // This class is move only.
  FanucOpcuaClient(const FanucOpcuaClient& other) = delete;
  FanucOpcuaClient& operator=(const FanucOpcuaClient& other) = delete;
  FanucOpcuaClient(FanucOpcuaClient&& other) noexcept;
  FanucOpcuaClient& operator=(FanucOpcuaClient&& other) noexcept = delete;

  // Selects the program on the robot controller.
  // This number is indicating the program in the style of PNS<0001 ... 9999>
  // By default, we're selecting PNS0003, hence program_number = 3. Must be > 0.
  absl::Status SelectProgram(int program_number);
  // Toggles the FANUC UI[5] to clear faults on the robot controller.
  absl::Status ClearFaults();
  // Toggles the FANUC UI[18] to start the stream motion program on the robot
  // controller.
  absl::Status StartProgram(int program_number);
  // Toggles the FANUC UI[4] to do a "cycle stop", which aborts the robot
  // program on the robot controller. This needs the option "Abort all programs
  // by CSTOPI" set to true on the FANUC controller.
  absl::Status StopProgram();

  // Retrieves the current software version of the FANUC control box. This is a
  // static function since creation of the SystemVariableMapping requires the
  // version identifier. This function opens a new connection to the OPCUA
  // server and is therefore very slow. use `StringToFanucControlBoxVersion()`
  // to convert the string to an enum.
  static absl::StatusOr<std::string> GetControlBoxVersionString(
      const std::string& controller_ip, uint16_t port = kOpcuaDefaultPort,
      absl::Duration timeout = kOpcuaResponseTimeout);

  struct Alarm {
    std::string description;
  };
  // Returns the active alarms on the robot controller.
  absl::StatusOr<std::vector<Alarm>> GetActiveAlarms(bool reconnect = false);
  // Returns the current operation mode of the robot controller, confirmed
  // values are T1, T2, Auto.
  absl::StatusOr<std::string> GetOperationModeString();
  absl::StatusOr<intrinsic_proto::icon::ModeOfSafeOperation> GetOperationMode();

  // Returns the system variable mappings. These are only applied when
  // connecting to the OPCUA server.
  const std::optional<SystemVariableMappings>& GetSystemVariableMappings()
      const {
    return system_variable_mappings_;
  }

  // Sets the payload system variables on the robot controller. The payload
  // index is specified by `payload_index` of the constructor.
  absl::Status SetPayload(const intrinsic::RobotPayloadBase& payload);
  // Reads the maximum payload mass from the FANUC robot controller.
  absl::StatusOr<float> GetMaxPayloadMass();
  // Gets the payload from the FANUC robot controller at index `payload_index_`
  // from the constructor.
  absl::StatusOr<intrinsic::RobotPayload> GetPayload();
  // Returns true if the single step mode is on.
  absl::StatusOr<bool> IsSingleStepModeOn();
  // Returns true if the emergency stop is active.
  absl::StatusOr<bool> IsEmergencyStopActive();
  // Checks that the active payload index on the FANUC robot controller is the
  // same as used for setting/reading the payload.
  absl::Status CheckPayloadIndex();

  // Returns the cycle duration of the robot controller, aka $SCR.$ITP_TIME.
  absl::StatusOr<absl::Duration> GetCycleDuration();

  // Returns the uptime of the robot control box.
  // Returns an error if there are general, unexpected errors, like no
  // connection to the robot.
  // `resolution` is the interval at which the uptime gets incremented by the
  // FANUC controller. This resolution depends on the controller model.
  // The overflow time is `2^32 * resolution` ms, e.g. 99 days
  // for the R-30iB+ and 50 days for the R-50iA. See `UptimeResolution()` to
  // query the resolution for a specific control box version.
  absl::StatusOr<absl::Duration> GetRobotControlBoxUptime(
      absl::Duration resolution);

  // Sets the cycle duration of the robot controller, aka $SCR.$ITP_TIME. After
  // setting the cycle duration, the robot controller needs to be restarted.
  absl::Status SetCycleDuration(absl::Duration cycle_duration);

  // Returns the current commanded joint positions of the robot controller.
  // Values in rad. The timestamp is omitted since the clocks of the
  // systems are not synchronized.
  absl::StatusOr<std::array<float, 6>> CommandedJointPositions();
  // Reads a part of the discrete inputs given by `offset` and `size` from the
  // FANUC robot controller.
  absl::StatusOr<PartialDiscreteIos> ReadPartialDiscreteIos(OpcuaIndex offset,
                                                            size_t size);
  // Reads a part of the input registers given by `offset` and `size` from the
  // FANUC robot controller.
  absl::StatusOr<PartialAnalogIos> ReadPartialInputRegisters(OpcuaIndex offset,
                                                             size_t size);
  // Reads a part of the coils (writeable output signals, i.e. DO, RO, Flags)
  // given by `offset` and `size` from the FANUC robot controller.
  absl::StatusOr<PartialDiscreteIos> ReadPartialCoils(OpcuaIndex offset,
                                                      size_t size);
  // Reads a part of the holding registers given by `range` from the FANUC
  // robot controller.
  absl::StatusOr<PartialHoldingRegisters> ReadPartialHoldingRegisters(
      std::pair<FanucIndex, FanucIndex> range);
  // Reads the partial holding registers as defined in the system variable
  // mappings from the FANUC robot controller.
  absl::StatusOr<PartialHoldingRegisters> ReadPartialHoldingRegisters();
  // Writes the partial holding registers with the given `values` starting at
  // `offset`. Offset uses zero-based indexing. So when using a FANUC mapping
  // address, which is one-based, subtract 1.
  absl::Status WritePartialHoldingRegisters(
      const PartialHoldingRegisters& partial_holding_registers);

  // Writes raw partial coils with the given `values` starting at `offset`.
  // Offset uses zero-based indexing.
  absl::Status WritePartialCoils(const PartialDiscreteIos& partial_coils);
  // Writes digital outputs with the given `values` starting at
  // `offset`. Offset uses zero-based indexing.
  absl::Status WriteDigitalOutputs(PartialDiscreteIos partial_outputs);

  // Returns whether the opcua client has a healthy connection to the server.
  bool IsConnected() const {
    absl::MutexLock lock(client_lock_);
    return opcua_client_.IsConnected();
  }
  // Tries to keep the connection to the opcua server in a healthy state and
  // reconnects if needed. If re-connection is attempted, this method may block
  // for many seconds.
  absl::Status KeepConnectionHealthyOrReconnect() {
    absl::MutexLock lock(client_lock_);
    return opcua_client_.KeepConnectionHealthyOrReconnect();
  }

  // Generates the minimal number of batches of partial holding registers to
  // write the given values. The batches are ordered by the first index of the
  // partial holding register.
  absl::StatusOr<std::vector<PartialHoldingRegisters>>
  GeneratePartialHoldingRegistersBatches(
      const absl::flat_hash_map<std::string, SystemVariableValue>&
          mapping_name_and_values) const;

 private:
  explicit FanucOpcuaClient(
      intrinsic::opcua::OpcuaClient opcua_client,
      absl::Duration opcua_command_delay, FanucIndex payload_index,
      OpcuaIndex index_offset,
      const SystemVariableMappings& system_variable_mappings,
      FanucControlBoxVersion control_box_version) noexcept;

  // Allows unit tests to inspect and manipulate
  // `bad_connection_since_system_variable_mapping_` to reproduce connection
  // loss scenarios deterministically.
  friend class FanucOpcuaClientTestPeer;

  // Registers the system variable mappings with the OPCUA client. This needs
  // to be called after the client is connected. Needs to be repeated if the
  // connection is lost and reestablished.
  absl::Status SetupSystemVariableMapping()
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(client_lock_);

  // Sets up the system variable mapping and clears
  // `bad_connection_since_system_variable_mapping_`. The flag is cleared
  // *before* the setup, so that a connection loss (and a possible implicit
  // reconnect by open62541) during the setup is not lost: the state callback
  // sets the flag again, and the setup is treated as failed with an
  // `UnavailableError`, since the mapping might be incomplete. On any error,
  // the flag is set (again), so that the mapping is set up again before the
  // next request.
  absl::Status SetupSystemVariableMappingAndClearFlag()
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(client_lock_);

  // Fully disconnects from and reconnects to the OPCUA server, sets up the
  // system variable mapping again and clears
  // `bad_connection_since_system_variable_mapping_` on success.
  absl::Status ReconnectAndSetupSystemVariableMapping()
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(client_lock_);

  // Sets up the system variable mapping again if
  // `bad_connection_since_system_variable_mapping_` is set. If the client is
  // already disconnected, reconnects directly when `reconnect` is true or
  // returns an `UnavailableError` when `reconnect` is false. Otherwise tries
  // `SetupSystemVariableMappingAndClearFlag()` first; if that fails and
  // `reconnect` is true, falls back to
  // `ReconnectAndSetupSystemVariableMapping()`, since the connection might be
  // half-open and requests on it just time out (if `reconnect` is false, the
  // error of `SetupSystemVariableMappingAndClearFlag()` is returned).
  // Returns true if a full reconnect was performed, false otherwise.
  absl::StatusOr<bool> RestoreSystemVariableMappingIfNeeded(bool reconnect)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(client_lock_);

  // Sends an OPC-UA request via `send_request` after restoring the system
  // variable mapping if needed. If the mapping restoration or the request fails
  // and `reconnect` is true, reconnects at most once and retries.
  // `operation_description` is used in the error message on failure (e.g.
  // "read from" or "write to").
  template <typename ResponseT>
  absl::StatusOr<ResponseT> ExecuteWithOptionalReconnect(
      absl::string_view operation_description, bool reconnect,
      absl::FunctionRef<ResponseT(intrinsic::opcua::OpcuaClient&)> send_request)
      ABSL_LOCKS_EXCLUDED(client_lock_);

  // Reads from the OPCUA server. If the connection was lost since the system
  // variable mapping was set up, the mapping is set up again first. If the
  // connection is lost (i.e. the mapping or the read fails) and `reconnect` is
  // true, the function fully reconnects once, sets up the system variable
  // mapping again and retries the read. If `reconnect` is false, an error is
  // returned instead.
  absl::StatusOr<::intrinsic::opcua::ReadResponse> Read(
      const intrinsic::opcua::ReadRequest& request, bool reconnect = true)
      ABSL_LOCKS_EXCLUDED(client_lock_);
  // Writes to the OPCUA server. If the connection was lost since the system
  // variable mapping was set up, the mapping is set up again first. If the
  // connection is lost (i.e. the mapping or the write fails) and `reconnect`
  // is true, the function fully reconnects once, sets up the system variable
  // mapping again and retries the write. If `reconnect` is false, an error is
  // returned instead.
  absl::StatusOr<::intrinsic::opcua::WriteResponse> Write(
      const intrinsic::opcua::WriteRequest& request, bool reconnect = false)
      ABSL_LOCKS_EXCLUDED(client_lock_);

  // Writes the partial holding registers as defined in the request. If
  // `reconnect` is true, reconnects once if the connection is lost (see
  // `Write()`). Only set it if repeating the write is safe.
  absl::Status WritePartialHoldingRegisters(
      const intrinsic::opcua::WriteRequest& request, bool reconnect = false)
      ABSL_LOCKS_EXCLUDED(client_lock_);

  mutable absl::Mutex client_lock_;
  // True if the state callback reported a non-good connect status (e.g. a
  // connection loss, an implicit reconnect by open62541, or our own
  // `Disconnect()`) since the system variable mapping was last set up
  // successfully. While true, the mapping must be set up again before the next
  // request.
  // During normal requests, the state callback runs synchronously inside
  // `opcua_client_` calls while `client_lock_` is held, so read-modify-write
  // sequences are serialized by `client_lock_`. It is `std::atomic<bool>`
  // rather than `bool ABSL_GUARDED_BY(client_lock_)` because the callback is
  // invoked through open62541 (where static thread-safety analysis cannot see
  // `client_lock_`, and locking `client_lock_` in the callback would deadlock)
  // and `~OpcuaClient()` also invokes it on disconnect during destruction
  // without holding `client_lock_`. Must outlive `opcua_client_`.
  std::atomic<bool> bad_connection_since_system_variable_mapping_ = false;
  intrinsic::opcua::OpcuaClient opcua_client_ ABSL_GUARDED_BY(client_lock_);
  // Offset of the user input signals in the holding registers.
  OpcuaIndex holding_register_ui_offset_ = OpcuaIndex(0);
  // Delay inserted after each OPC-UA command (e.g. payload change or clearing
  // faults, *not* robot control) since the result of the commands cannot be
  // read.
  absl::Duration opcua_command_delay_;
  // System variable mappings to read/write System Variables from/to the robot
  // controller.
  intrinsic::InvalidUntilSet<SystemVariableMappings> system_variable_mappings_;
  // One-based index of the payload to use for setting/reading the payload. This
  // will also be compared to the active payload index on the FANUC robot
  // controller.
  FanucIndex payload_index_ = FanucIndex(0);
  FanucControlBoxVersion control_box_version_;
};

// Convenience class to read and write system variables from/to the FANUC robot
// controller.
class MappingAccessor {
 public:
  explicit MappingAccessor(FanucOpcuaClient& opcua_client)
      : opcua_client_(opcua_client) {}

  // Reads the 16 bit integer at `mapping_name` from the holding registers. If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server.
  absl::StatusOr<int16_t> Get16BitInteger(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Reads the 32 bit unsigned integer at `mapping_name` from the holding
  // registers. If `partial_holding_registers` is provided, it will be used
  // instead of reading the full holding registers directly from the OPCUA
  // server.
  absl::StatusOr<uint32_t> Get32BitUnsignedInteger(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Reads the 32 bit integer at `mapping_name` from the holding registers. If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server.
  absl::StatusOr<int32_t> Get32BitInteger(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Reads the 32 bit float at `mapping_name` from the holding registers.  If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server.
  absl::StatusOr<float> Get32BitFloat(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Reads the string at `mapping_name` from the holding registers. If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server.
  absl::StatusOr<std::string> GetString(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Reads the frame at `mapping_name` from the holding registers. If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server.
  absl::StatusOr<intrinsic::Pose3d> GetFrame(
      absl::string_view mapping_name,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  // Writes the 16 bit integer at `mapping_name` to the holding registers.
  absl::Status Write16BitInteger(absl::string_view mapping_name, int16_t value);
  // Writes the string in `value` at `mapping_name` to the holding registers.
  absl::Status WriteString(absl::string_view mapping_name,
                           absl::string_view value);

 private:
  // Reads the value at `mapping_name` from the holding registers. If
  // `partial_holding_registers` is provided, it will be used instead of reading
  // the full holding registers directly from the OPCUA server. If
  // `mapping_size` is provided, it will be used to check that the used mapping
  // has the correct size.
  absl::StatusOr<std::vector<int16_t>> GetValue(
      absl::string_view mapping_name, std::optional<size_t> mapping_size,
      const std::optional<std::vector<int16_t>>& partial_holding_registers =
          std::nullopt);
  FanucOpcuaClient& opcua_client_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_H_
