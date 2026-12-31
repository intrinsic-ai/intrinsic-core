<!--
Copyright 2026 Intrinsic Innovation LLC

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    https://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
-->
# ABB Hardware Module

> [!NOTE]
> Developed and maintained by Intrinsic. Not an official product of ABB.

## Overview

This directory contains the ICON Hardware Module (HWM) implementation for ABB robots communicating via ABB's robot controller interface.

## Supported Robot Models & Device Targets

| Robot Model | `intrinsic_hardware_device` Bazel Target | Asset ID |
| :--- | :--- | :--- |
| **IRB 1300-10/1.15** | `:abb_irb_1300_10_115_hardware_module` | `ai.intrinsic.abb_irb_1300_10_115_hardware_module` |

## Documentation

For documentation on setting up ABB robots with Intrinsic Flowstate, see the [ABB Setup Guide](https://flowstate.intrinsic.ai/docs/guides/commission_solution/set_up_robot/abb_rws_egm_setup/).

## Digital IO

The hardware module can exchange digital inputs and outputs of the robot
controller with ICON. Digital IO is off unless `digital_io` is set in the
module's `AbbConfig` (see
[`abb_config.proto`](../../../../../third_party/abb_hardware_module/abb_hwm/abb_config.proto)):

```textproto
digital_io: {
  transport: EGM            # or RWS
  input_signals: "DI_1"     # digital inputs (DI) on the controller
  output_signals: "DO_1"    # digital outputs (DO) on the controller
}
```

The signals must exist on the controller. In `PrepareForMotion`, the module
checks over RWS that every configured signal exists and has the right type,
and fails with an error naming the signal otherwise. At most 37 signals
(inputs and outputs together) are supported.

### Transports

- **`RWS`**: signals are read and written over Robot Web Services from a
  non-realtime thread. Input and output changes arrive through an RWS
  subscription; all signals are also re-read periodically. Outputs need the
  access level `All` on the controller to be writable remotely in AUTO mode.
- **`EGM`**: signal values travel in the EGM RAPID data channel, next to the
  EGM position stream or joint motion, and are synchronized with it. In
  `PrepareForMotion`, the module loads two RAPID modules into task `T_ROB1`
  over RWS: `TRobEgmIo` and a patched copy of the StateMachine Add-In's
  `TRobEGM` module (both embedded in the binary, only reloaded when their
  version differs). The Add-In restores its original `TRobEGM` when RAPID is
  reset or the system is reinstalled; the next `PrepareForMotion` loads the
  patched one again. Requires an OmniCore controller with the EGM RAPID data
  channel; tested on RobotWare 7.21.

  One-time controller setup for the EGM transport: a deviceless digital input
  `EGM_IO_TRIG` with access level `All`. Create it in the IO configuration
  (Configuration > I/O System > Signal: Name `EGM_IO_TRIG`, Type of Signal
  `Digital Input`, no device, Access Level `All`) and restart the controller.

### ICON configuration

The module advertises three hardware interfaces for digital IO:
`digital_outputs` (commands), `digital_inputs` and `digital_output_state`
(the actual output levels on the controller). The `ai.intrinsic.dio_*` skills
use them through an ADIO part in ICON (`HalADIOPart`), configured next to the
arm part with the safety action `intrinsic.empty`, for example:

```textproto
digital_outputs {
  interface { module_name: "<hardware module>" interface_name: "digital_outputs" }
  export_name: "outputs"
}
digital_inputs {
  interface { module_name: "<hardware module>" interface_name: "digital_inputs" }
  export_name: "inputs"
}
digital_inputs {
  interface { module_name: "<hardware module>" interface_name: "digital_output_state" }
  export_name: "output_state"
}
```

The ADIO part and its skills address signals by index, in the order of
`input_signals` and `output_signals`, not by name. Reordering a list silently
changes which physical signal an index drives. When a list changes, give the
blocks a new `export_name` (e.g. with a version suffix), so a process built
against the old order fails with "block not found" instead of driving the
wrong signal.

### Limitations

- ICON only applies commands while motion is enabled, so outputs are not
  written while the robot is disabled. With the EGM transport, inputs are also
  updated more slowly while disabled.
- EGM transport: IO pauses for about 2 s when EGM switches between the
  position stream and joint motion, and is not serviced while a RAPID routine
  started through the StateMachine runs.
