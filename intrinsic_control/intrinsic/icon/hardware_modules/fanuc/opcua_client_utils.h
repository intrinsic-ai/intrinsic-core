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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_UTILS_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_UTILS_H_

#include <sys/types.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/check.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/eigenmath/types.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_config.pb.h"
#include "intrinsic/math/pose3.h"
#include "intrinsic/util/status/ret_check.h"
#include "ortools/base/strong_int.h"

namespace fanuc {
DEFINE_STRONG_INT_TYPE(OpcuaIndex, size_t);
DEFINE_STRONG_INT_TYPE(FanucIndex, uint16_t);

constexpr absl::string_view kFanucUaServerPath = "/FANUC/NanoUaServer";

// OPCUA expects raw strings for the node IDs.
// Node IDs as found in the FANUC OPCUA server. More information can be found in
// B-83284EN-2_10.
constexpr const char* kHoldingRegistersNodeId = "ns=1;i=304";
constexpr const char* kDiscreteInputsNodeId = "ns=1;i=301";
constexpr const char* kInputRegistersNodeId = "ns=1;i=303";
constexpr const char* kCoilsNodeId = "ns=1;i=302";
constexpr const char* kCommandeNodeId = "ns=1;i=305";
constexpr const char* kOperationStateNodeId = "ns=2;s=OperationState";
constexpr const char* kModeStateNodeId = "ns=2;s=ModeState";
constexpr const char* kAlarmNodeId = "ns=2;s=Alarm";
constexpr const char* kCommandedJointPositionsNodeId = "ns=2;s=Position";
constexpr const char* kVersionNodeId = "ns=2;s=Version";

// Special system variable mapping names
constexpr absl::string_view kPayloadMassMappingName = "payload_mass";
constexpr absl::string_view kCurrentPayloadIndexMappingName =
    "current_payload_index";
constexpr absl::string_view kMaxPayloadMappingName = "max_payload";
constexpr absl::string_view kCycleDurationMappingName = "cycle_duration";
constexpr absl::string_view kUserInputSignalsMappingName = "user_input_signals";
constexpr absl::string_view kSingleStepMappingName = "singlestep";
constexpr absl::string_view kFastClockSystemMappingName = "fast_clock";
constexpr absl::string_view kNoVariableSet = "<None>";

// The default name of the system variable to use for the user input signals.
// The index is one-based and is the offset of the first user input signal.
// Starting from this index, 18 inputs are used.
constexpr absl::string_view kUserInputSignalsVarName = "UI[1]";

// The FANUC payload index used to set the payload. Must be the same as in the
// Intrinsic teach pendant program. This is checked after setting the payload.
constexpr FanucIndex kDefaultPayloadIndex(1);
// The comment to set on the payload. Shown on the teach pendant.
constexpr absl::string_view kPayloadComment = "Flowstate";

// As defined in the FANUC OPCUA manual, 0.0 means it's a float.
constexpr float kFloatMappingMultiplier = 0.0;
// The default multiplier for integer system variable mappings. This means the
// value on FANUC side is used as is.
constexpr float kIntMappingMultiplier = 1.0;

// Number of holding registers for a user defined frame.
constexpr size_t kFrameVariableSize = 12;

// Network port of the FANUC OPCUA server.
constexpr uint16_t kOpcuaDefaultPort = 4880;

// Timeout to use for OPCUA connections.
constexpr absl::Duration kOpcuaResponseTimeout = absl::Seconds(5);

// Size of the coil array (array for all kinds if digital IOs) of the OPCUA
// server.
constexpr size_t kCoilCount = 30000;

// FANUC Control box that are support by Flowstate.
enum class FanucControlBoxVersion { kUnknown, kR30iBPlus, kR50iA };

struct FanucVersion {
  // Raw version string as received from FANUC, e.g. 7DF5/53
  std::string raw_version;
  // Parsed control box type.
  FanucControlBoxVersion type = FanucControlBoxVersion::kUnknown;
  // Patch version of a version string, i.e. the number after the slash.
  int patch = 0;
};

// Only parses supported versions.
absl::StatusOr<FanucVersion> StringToFanucControlBoxVersion(
    absl::string_view version_string);

// Returns the resolution in which FANUC measures the uptime, e.g. an uptime
// value of 10 would mean with a resolution of 2ms that the uptime is 20ms. The
// uptime is measured by the clock of the FANUC control box.
absl::StatusOr<absl::Duration> UptimeResolution(FanucControlBoxVersion version);

// Returns the conversion platform for a specific platform version from
// Flowstate inertia units (SI unit, i.e. kgm^2) to the given FANUC version.
// The returned value needs to be multiplied with the Flowstate value to get the
// FANUC value.
absl::StatusOr<double> InertiaConversionFactor(FanucControlBoxVersion version);

// Mapping for a system variable. See 55.3 in B-83284EN-2_09.
struct SystemVariableMapping {
  // The address of the system variable. Starts at 1.
  FanucIndex address;
  // The size of the system variable in 16-bit words.
  uint16_t size;
  // The name of the system variable to map, e.g.
  // "$PARAM_GROUP[1].$MAX_PAYLOAD". If not set, this system variable does not
  // exist on the current controller. This is needed since there are different
  // controller versions with different system variables. This allows graceful
  // handling of these differences without hiding wrong usage by not defining a
  // system variable.
  std::optional<std::string> var_name;
  // The multiplier to apply to the value. This is defined by FANUC. 0.0 means
  // it's a float. All other values lead to a multiplication by the value
  // and conversion to integer. The value is rounded off to no decimal place.
  float multiplier;
};

inline bool operator==(const SystemVariableMapping& lhs,
                       const SystemVariableMapping& rhs) {
  return lhs.address == rhs.address && lhs.size == rhs.size &&
         lhs.var_name == rhs.var_name && lhs.multiplier == rhs.multiplier;
}

// Values are to be used as bitmask. These values are reported via OPCUA in
// "ns=2;s=OperationState".
enum class OperationState {
  ESTOP = 1,
  ABORT = 2,
  PROGRUN = 4,
  PAUSED = 8,
  HELD = 16,
  FAULT = 32,
  TPENBL = 64,   // Teach pendant enabled
  BATALM = 128,  // Battery alarm
  BUSY = 256
};

// This class is used to map system variables to addresses. Mappings that are
// always needed are added in the constructor. The mappings are used to read and
// write system variables (e.g. `$R[x]` or `$PLST_GRP1[x], etc.`) via OPCUA.
// The system variable mapping differs significantly between versions.
class SystemVariableMappings {
 public:
  SystemVariableMappings() = default;
  SystemVariableMappings(SystemVariableMappings&& other) = default;
  SystemVariableMappings& operator=(SystemVariableMappings&& other) = default;
  SystemVariableMappings(const SystemVariableMappings& other) = default;
  SystemVariableMappings& operator=(const SystemVariableMappings& other) =
      default;

  // Constructs the system variable mappings with the default mappings needed
  // for normal operation.
  // `address_start` is the first, one-based address to use for the mappings.
  // `payload_index` is the index of the payload to set.
  // `user_input_signals_name` is the string representing the discrete inputs to
  // use for controlling the user input signals. Starting from the given address
  // 18 IOs will be used by the HWM to select programs, start a program, clear
  // faults etc. "UI[1]" means direct control of the user inputs. By using a
  // different register type, it is possible to redirect the user input signals
  // coming from the HWM to a different register. It is the user's
  // responsibility to make sure that the register type is correctly mapped on
  // FANUC side to control the state of the robot controller.
  static absl::StatusOr<SystemVariableMappings> CreateForR30iBPlus(
      FanucIndex address_start, FanucIndex payload_index,
      absl::string_view user_input_signals_var_name = kUserInputSignalsVarName);
  static absl::StatusOr<SystemVariableMappings> CreateForR50iA(
      FanucIndex address_start, FanucIndex payload_index,
      absl::string_view user_input_signals_var_name = kUserInputSignalsVarName);
  // Adds a mapping to the mappings. This can be used to add custom mappings. If
  // `mapping_name` is provided, the mapping is added with that name. Otherwise,
  // the mapping is added with the variable name as name.
  absl::StatusOr<FanucIndex> AddMapping(
      const SystemVariableMapping& mapping,
      std::optional<absl::string_view> mapping_name = std::nullopt);
  // Returns the mapping with the given name.
  // Returns NotFoundError if the mapping specified by `mapping_name` is not
  // found.
  absl::StatusOr<SystemVariableMapping> GetMapping(
      absl::string_view mapping_name) const;
  // Returns all mappings.
  const absl::flat_hash_map<std::string, SystemVariableMapping>& Mappings()
      const {
    return mappings_;
  }
  // Returns the full range of addresses that is used by the mappings.
  // Returns the min address and max address + size. Use this to only access the
  // necessary range of addresses from the holding registers when reading or
  // writing.
  std::pair<FanucIndex, FanucIndex> ComputeUsedHoldingRegisterRange() const;

 private:
  // Adds the mappings needed for the payload at index `payload_index` starting
  // at `address_start`. Adds all payload related mappings, e.g. payload mass,
  // inertia, etc. consecutive to each other, so that the payload can be read
  // and written in one go.
  absl::StatusOr<FanucIndex> AddConsecutivePayloadMappingsForR30iBPlus(
      FanucIndex address_start, FanucIndex payload_index);
  absl::StatusOr<FanucIndex> AddConsecutivePayloadMappingsForR50iA(
      FanucIndex address_start, FanucIndex payload_index);
  absl::flat_hash_map<std::string, SystemVariableMapping> mappings_;
};

inline std::ostream& operator<<(std::ostream& os,
                                const SystemVariableMapping& mapping) {
  return os << "address: " << mapping.address << " size: " << mapping.size
            << " var_name: " << mapping.var_name.value_or(kNoVariableSet.data())
            << " multiplier: " << mapping.multiplier;
}

inline std::ostream& operator<<(std::ostream& os,
                                const SystemVariableMappings& mappings) {
  for (const auto& [name, mapping] : mappings.Mappings()) {
    os << name << ":\t" << mapping << "\n";
  }
  return os;
}

// Converts 2 int16_t starting at the address of `value` to a uint32_t.
// Considers if the two int16_t are not properly 32bit aligned.
inline uint32_t Convert2Int16ToUInt32(const int16_t* value) {
  // We need first to cast the int16 value to uint16_t to also get the sign bit
  // correctly. Then we shift and add the two uint16_t values to get the
  // uint32_t value. Finally we cast it back to int32_t.
  const uint32_t value_uint32 =
      static_cast<uint32_t>(std::bit_cast<uint16_t>(value[0])) |
      (static_cast<uint32_t>(std::bit_cast<uint16_t>(value[1])) << 16);
  return value_uint32;
}

// Converts 2 int16_t starting at the address of `value` to a float. Considers
// if the two int16_t are not properly 32bit aligned.
inline float Convert2Int16ToFloat(const int16_t* value) {
  const uint32_t value_uint32 = Convert2Int16ToUInt32(value);
  return std::bit_cast<float>(value_uint32);
}

// Converts 2 int16_t starting at the address of `value` to a int32_t.
// Considers if the two int16_t are not properly 32bit aligned.
inline int32_t Convert2Int16ToInt32(const int16_t* value) {
  const uint32_t value_uint32 = Convert2Int16ToUInt32(value);
  return std::bit_cast<int32_t>(value_uint32);
}

// Converts 12 int16_t to a Pose3d.
inline absl::StatusOr<intrinsic::Pose3d> Convert12Int16ToPose3d(
    const absl::Span<const int16_t> values) {
  // There are some additional options for coordinate frames displayed on the
  // FANUC controller that indicate the robot's configuration: The integer
  // values CFG_TURN_NO1, CFG_TURN_NO2, CFG_TURN_NO3 indicate the turn numbers
  // in case joints 1, 4 and 6  can rotate continuously. The Boolean values
  // CFG_FLIP, CFG_LEFT, CFG_UP and CFG_FRONT indicate the configuration of
  // particular joints. The guide does not specify how these values can be
  // parsed from the output. We neglect this information and just use
  // translation and Euler angles as we are performing motion planning
  // ourselves.
  INTR_RET_CHECK_GE(values.size(), kFrameVariableSize);
  // FANUC stores angles in degrees and distances in millimeters while we
  // internally use SI units.
  constexpr double deg_to_rad = std::numbers::pi / 180.0;
  constexpr double mm_to_m = 1.0 / 1000.0;
  // See slide 23 in "How to access customized data with Holding Registers?" in
  // the presentation "OPC UA Server on FANUC R-30iB Plus Robots" for more
  // details.
  // The values are stored in the following order: x, y, z, roll, pitch, yaw
  // where x, y, z are in millimeters and roll, pitch, yaw are in degrees.
  const float x = Convert2Int16ToFloat(values.data()) * mm_to_m;
  const float y = Convert2Int16ToFloat(values.data() + 2) * mm_to_m;
  const float z = Convert2Int16ToFloat(values.data() + 4) * mm_to_m;
  const float yaw = Convert2Int16ToFloat(values.data() + 6) * deg_to_rad;
  const float pitch = Convert2Int16ToFloat(values.data() + 8) * deg_to_rad;
  const float roll = Convert2Int16ToFloat(values.data() + 10) * deg_to_rad;
  // FANUC uses XYZ (WPR) convention for rotations.
  const intrinsic::eigenmath::Quaterniond quaternion =
      Eigen::AngleAxisd(yaw, intrinsic::eigenmath::Vector3d::UnitX()) *
      Eigen::AngleAxisd(pitch, intrinsic::eigenmath::Vector3d::UnitY()) *
      Eigen::AngleAxisd(roll, intrinsic::eigenmath::Vector3d::UnitZ());
  const intrinsic::eigenmath::Vector3d translation(x, y, z);
  const intrinsic::Pose3d pose(quaternion, translation);
  return pose;
}

inline int16_t Float32ToLowerInt16Part(float value) {
  int16_t* int16_t_array = reinterpret_cast<int16_t*>(&value);
  return int16_t_array[0];
}

inline int16_t Float32ToUpperInt16Part(float value) {
  int16_t* int16_t_array = reinterpret_cast<int16_t*>(&value);
  return int16_t_array[1];
}

// Converts a string size to 16-bit word count, i.e. a two characters fit into
// one 16 bit word. If size is odd, the number of 16-bit words is rounded up.
uint16_t StringSizeTo16BitWordCount(size_t size);

// Converts a FANUC (one-based) index to an OPCUA (zero-based) index.
OpcuaIndex ToOpcuaIndex(FanucIndex fanux_index);
// Converts an OPCUA (zero-based) index to a FANUC (one-based) index.
// `opcua_index` must be < 65535.
FanucIndex ToFanucIndex(OpcuaIndex opcua_index);

struct PartialHoldingRegisters {
  std::vector<int16_t> values;
  // Zero-based offset of the values in the holding registers.
  OpcuaIndex offset;
};

struct PartialDiscreteIos {
  std::vector<bool> values;
  // Zero-based offset of the values in the discrete inputs.
  OpcuaIndex offset;
};

struct PartialAnalogIos {
  std::vector<uint16_t> values;
  // Zero-based offset of the values in the input registers.
  OpcuaIndex offset;
};

// A FANUC system variable value can be a 16-bit int, a 32-bit int, a 32-bit
// float or string.
using SystemVariableValue = std::variant<int16_t, int32_t, float, std::string>;

// IOs are available from multiple OPCUA fields, depending on the register type.
enum class OpcuaIoSourceType { kDiscreteInputs, kCoils, kInputRegisters };

struct OpcuaIoSource {
  OpcuaIoSourceType type;
  // Zero-based index of the first IO belonging to a register type.
  int start_index;
  // Zero-based index of the last IO belonging to a register type.
  int end_index;
};

// Returns a mapping from register type to the OPCUA source fields and address
// range.
inline const absl::flat_hash_map<
    intrinsic_proto::icon::FanucConfig::IOBlockConfig::RegisterType,
    OpcuaIoSource>&
GetAddressRangeMapping() {
  using BlockConfig = intrinsic_proto::icon::FanucConfig::IOBlockConfig;
  // From FANUC manual B-83284EN-2/09, Chapter 55.2.3.
  static auto* address_range_mapping =
      new absl::flat_hash_map<BlockConfig::RegisterType, OpcuaIoSource>{
          {BlockConfig::DIGITAL_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 0, 9999}},
          {BlockConfig::DIGITAL_OUTPUT,
           OpcuaIoSource{OpcuaIoSourceType::kCoils, 0, 9999}},
          {BlockConfig::ANALOG_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kInputRegisters, 2000, 2999}},
          {BlockConfig::ROBOT_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 10000, 19999}},
          {BlockConfig::ROBOT_OUTPUT,
           OpcuaIoSource{OpcuaIoSourceType::kCoils, 10000, 19999}},
          {BlockConfig::USER_OPERATOR_PANEL_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 20000, 20999}},
          {BlockConfig::USER_OPERATOR_PANEL_OUTPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 21000, 21998}},
          {BlockConfig::STANDARD_OPERATOR_PANEL_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 22000, 22999}},
          {BlockConfig::STANDARD_OPERATOR_PANEL_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 23000, 24000}},
          {BlockConfig::WELD_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 24000, 24999}},
          {BlockConfig::WELD_OUTPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 25000, 25999}},
          {BlockConfig::WIRE_SOLDERING_INPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 26000, 26999}},
          {BlockConfig::WIRE_SOLDERING_OUTPUT,
           OpcuaIoSource{OpcuaIoSourceType::kDiscreteInputs, 27000, 27999}},
          {BlockConfig::FLAG,
           OpcuaIoSource{OpcuaIoSourceType::kCoils, 20000, 29999}},
      };
  return *address_range_mapping;
}

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_OPCUA_CLIENT_UTILS_H_
