#ifndef ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_TYPES_H_
#define ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_TYPES_H_

#include <bitset>
#include <cstdint>
#include <string>
#include <vector>

namespace abb_hardware_module {

// Maximum total number of digital input and output signals. Limited by the EGM
// RAPID data channel (40 dnum values per direction, of which 3 are used for
// framing). The same limit applies to all transports.
inline constexpr int kMaxDigitalSignals = 37;

using DigitalSignalBits = std::bitset<kMaxDigitalSignals>;

// Names of the controller signals, in interface order.
struct DigitalIoSignals {
  std::vector<std::string> inputs;
  std::vector<std::string> outputs;
};

// Commanded output levels, bit i corresponds to DigitalIoSignals::outputs[i].
struct DigitalOutputCommand {
  DigitalSignalBits value;
  // Incremented whenever `value` changes.
  uint32_t generation = 0;
};

// Signal levels as last reported by the controller. Bit i corresponds to
// DigitalIoSignals::inputs[i] or DigitalIoSignals::outputs[i], respectively.
struct DigitalIoState {
  DigitalSignalBits inputs;
  // Actual output levels on the controller.
  DigitalSignalBits output_actual;
  // Generation of the last DigitalOutputCommand applied on the controller.
  uint32_t applied_generation = 0;
  // False until the respective values have been received from the controller.
  bool inputs_valid = false;
  bool outputs_valid = false;
};

}  // namespace abb_hardware_module

#endif  // ABB_HARDWARE_MODULE_ABB_HWM_DIGITAL_IO_DIGITAL_IO_TYPES_H_
