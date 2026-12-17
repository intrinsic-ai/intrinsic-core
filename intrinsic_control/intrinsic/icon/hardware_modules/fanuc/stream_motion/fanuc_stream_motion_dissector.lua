-- Copyright 2026 Intrinsic Innovation LLC
--
-- Licensed under the Apache License, Version 2.0 (the "License");
-- you may not use this file except in compliance with the License.
-- You may obtain a copy of the License at
--
--     https://www.apache.org/licenses/LICENSE-2.0
--
-- Unless required by applicable law or agreed to in writing, software
-- distributed under the License is distributed on an "AS IS" BASIS,
-- WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
-- See the License for the specific language governing permissions and
-- limitations under the License.

--[[ fanuc_stream_motion_dissector.lua
Custom Wireshark dissector for the FANUC Stream Motion protocol (J519).

Copy this file to ~/.local/lib/wireshark/plugins/ and restart Wireshark.
Then, in Wireshark, go to "Analyze" -> "Enabled Protocols..." and make sure
"FANUC_STREAM_MOTION" is enabled. The dissector should automatically parse and
decode the Stream Motion UDP packets.

For more details on the plugin folder refer to the official guide
https://www.wireshark.org/docs/wsug_html_chunked/ChPluginFolders.html.
For general information on Wireshark dissectors refer to:
https://www.wireshark.org/docs/wsdg_html_chunked/ChapterDissection.html.

This dissector supports both the legacy (strict) as well as the ROS 2
(auto-clamping) Stream Motion protocol. ]]

local fanuc_stream_motion_proto =
  Proto("fanuc_stream_motion", "FANUC J519 Stream Motion Protocol")

-- ==========================================
-- Protocol constants
-- ==========================================

-- Default UDP ports for the Stream Motion protocol.
local J519_PORT_1 = 60007
local J519_PORT_2 = 60008
local DEFAULT_J519_PORT = 60015
local DEFAULT_PORTS_RANGE =
  string.format("%d-%d,%d", J519_PORT_1, J519_PORT_2, DEFAULT_J519_PORT)

-- Data type sizes in bytes.
local SZ_UINT8 = 1
local SZ_UINT16 = 2
local SZ_INT32 = 4
local SZ_UINT32 = 4
local SZ_FLOAT = 4
local SZ_DOUBLE = 8

-- Size of arrays in number of elements.
local MAX_AXES = 9
local SZ_IO_BUFFER_AUTO_CLAMPED = 256

-- Axis display labels.
local CARTESIAN_LABELS = {
  "x",
  "y",
  "z",
  "w",
  "p",
  "r",
  "Extended axis 1",
  "Extended axis 2",
  "Extended axis 3",
}

local JOINT_LABELS = {
  "Joint 1",
  "Joint 2",
  "Joint 3",
  "Joint 4",
  "Joint 5",
  "Joint 6",
  "Extended axis 1",
  "Extended axis 2",
  "Extended axis 3",
}

-- Protocol packet types.
local PKT_STRICT_STATUS = 0
local PKT_STRICT_CMD_SP = 1
local PKT_STATUS_OUTPUT_STOP = 2
local PKT_LIMITS_GET = 3
local PKT_CURRENT_CMD_POS = 4
local PKT_STRICT_CMD_DP = 5
local PKT_VERSION_GET = 6
local PKT_CTRL_CONFIG_GET = 7
local PKT_CTRL_CONFIG_SET = 8
local PKT_AUTO_CLAMPED_STATUS_START = 200
local PKT_AUTO_CLAMPED_CMD = 201
local PKT_AUTO_CLAMPED_STATUS = 202
local PKT_AUTO_CLAMPED_GPIO_CONFIG_SET = 203
local PKT_AUTO_CLAMPED_STATUS_FORCE = 204
local PKT_AUTO_CLAMPED_FORCE_SENSOR_CONFIG_SET = 205
-- Protocol version numbers.
local VERSION_1 = 1
local VERSION_2 = 2
local VERSION_3 = 3
local VERSION_4 = 4

-- GPIO types (strict protocol).
local IO_TYPE_STRICT_NONE = 0
local IO_TYPE_STRICT_DI = 1
local IO_TYPE_STRICT_DO = 2
local IO_TYPE_STRICT_RI = 8
local IO_TYPE_STRICT_RO = 9
local IO_TYPE_STRICT_SI = 11
local IO_TYPE_STRICT_SO = 12
local IO_TYPE_STRICT_WI = 16
local IO_TYPE_STRICT_WO = 17
local IO_TYPE_STRICT_UI = 20
local IO_TYPE_STRICT_UO = 21
local IO_TYPE_STRICT_WSI = 26
local IO_TYPE_STRICT_WSO = 27
local IO_TYPE_STRICT_F = 35
local IO_TYPE_STRICT_M = 36

-- GPIO command types (auto-clamping protocol).
local GPIO_CMD_NONE = 0
local GPIO_CMD_IO_CMD = 1
local GPIO_CMD_IO_STATE = 2
local GPIO_CMD_NUM_REG_CMD = 3
local GPIO_CMD_NUM_REG_STATE = 4

-- GPIO types (auto-clamping protocol).
local IO_TYPE_AUTO_CLAMPED_NONE = -1
local IO_TYPE_AUTO_CLAMPED_DO = 0
local IO_TYPE_AUTO_CLAMPED_DI = 1
local IO_TYPE_AUTO_CLAMPED_RO = 2
local IO_TYPE_AUTO_CLAMPED_RI = 3
local IO_TYPE_AUTO_CLAMPED_AO = 4
local IO_TYPE_AUTO_CLAMPED_AI = 5
local IO_TYPE_AUTO_CLAMPED_F = 6
local IO_TYPE_AUTO_CLAMPED_FLOAT = 7

-- Last command indicators.
local LAST_COMMAND_FALSE = 0
local LAST_COMMAND_TRUE = 1

-- Command space types.
local CMD_SPACE_CARTESIAN = 0
local CMD_SPACE_JOINT = 1

-- Limit types.
local LIMIT_TYPE_VELOCITY = 0
local LIMIT_TYPE_ACCELERATION = 1
local LIMIT_TYPE_JERK = 2

-- Position references.
local POS_REF_FACEPLATE = 0
local POS_REF_TCP = 1

-- Contact stop status (auto-clamping protocol).
local CONTACT_STOP_NON_COLLABORATIVE = 0
local CONTACT_STOP_SAFE = 1
local CONTACT_STOP_STOP = 2
local CONTACT_STOP_DISABLED = 3
local CONTACT_STOP_ESCAPE = 4

-- Motion control types (auto-clamping protocol).
local MOTION_CONTROL_IO = 0
local MOTION_CONTROL_MOTION_AND_IO = 1

-- Force sensor configuration (auto-clamping protocol).
local FORCE_SENSOR_UNSELECTED = 0
local FORCE_SENSOR_EMBEDDED = 1
local FORCE_SENSOR_EXTERNAL = 2
local FORCE_SENSOR_UNAVAILABLE = 0xffffffff

-- Force sensor reset types (auto-clamping protocol).
local FORCE_SENSOR_RESET_NONE = 0
local FORCE_SENSOR_RESET_DO = 1

-- ==========================================
-- Enum labels
-- ==========================================

local packet_types_to_robot = {
  [PKT_STRICT_STATUS] = "Strict Status Output Start",
  [PKT_STRICT_CMD_SP] = "Strict Command (SP)",
  [PKT_STATUS_OUTPUT_STOP] = "Status Output Stop",
  [PKT_LIMITS_GET] = "Limits Get Request",
  [PKT_CURRENT_CMD_POS] = "Current Command Position Request",
  [PKT_STRICT_CMD_DP] = "Strict Command (DP)",
  [PKT_VERSION_GET] = "Version Number Get Request",
  [PKT_CTRL_CONFIG_GET] = "Controller Configuration Get Request",
  [PKT_CTRL_CONFIG_SET] = "Controller Configuration Set",
  [PKT_AUTO_CLAMPED_STATUS_START] = "Auto Clamped Status Output Start",
  [PKT_AUTO_CLAMPED_CMD] = "Auto Clamped Command",
  [PKT_AUTO_CLAMPED_GPIO_CONFIG_SET] = "GPIO Configuration Set Request",
  [PKT_AUTO_CLAMPED_FORCE_SENSOR_CONFIG_SET] = "Force Sensor Configuration Set",
}

local packet_types_from_robot = {
  [PKT_STRICT_STATUS] = "Strict Status",
  [PKT_LIMITS_GET] = "Limits Get Response",
  [PKT_CURRENT_CMD_POS] = "Current Command Position Response",
  [PKT_VERSION_GET] = "Version Number Get Response",
  [PKT_CTRL_CONFIG_GET] = "Controller Configuration Get Response",
  [PKT_AUTO_CLAMPED_STATUS] = "Auto Clamped Status",
  [PKT_AUTO_CLAMPED_GPIO_CONFIG_SET] = "GPIO Configuration Set Response",
  [PKT_AUTO_CLAMPED_STATUS_FORCE] = "Auto Clamped Status With Force",
}

local protocol_versions = {
  [VERSION_1] = "Version 1",
  [VERSION_2] = "Version 2",
  [VERSION_3] = "Version 3",
  [VERSION_4] = "Version 4",
}

local last_command_types = {
  [LAST_COMMAND_FALSE] = "False",
  [LAST_COMMAND_TRUE] = "True",
}

local command_space_types = {
  [CMD_SPACE_CARTESIAN] = "Cartesian",
  [CMD_SPACE_JOINT] = "Joint",
}

local limit_types = {
  [LIMIT_TYPE_VELOCITY] = "Velocity",
  [LIMIT_TYPE_ACCELERATION] = "Acceleration",
  [LIMIT_TYPE_JERK] = "Jerk",
}

local position_references = {
  [POS_REF_FACEPLATE] = "Face Plate Position",
  [POS_REF_TCP] = "TCP Position",
}

local contact_stop_statuses = {
  [CONTACT_STOP_NON_COLLABORATIVE] = "Non-collaborative",
  [CONTACT_STOP_SAFE] = "Safe",
  [CONTACT_STOP_STOP] = "Stop",
  [CONTACT_STOP_DISABLED] = "Disabled",
  [CONTACT_STOP_ESCAPE] = "Escape",
}

local gpio_types_strict = {
  [IO_TYPE_STRICT_NONE] = "None",
  [IO_TYPE_STRICT_DI] = "Digital Input (DI)",
  [IO_TYPE_STRICT_DO] = "Digital Output (DO)",
  [IO_TYPE_STRICT_RI] = "Robot Input (RI)",
  [IO_TYPE_STRICT_RO] = "Robot Output (RO)",
  [IO_TYPE_STRICT_SI] = "Standard Operator Panel Input (SI)",
  [IO_TYPE_STRICT_SO] = "Standard Operator Panel Output (SO)",
  [IO_TYPE_STRICT_WI] = "Welding Input (WI)",
  [IO_TYPE_STRICT_WO] = "Welding Output (WO)",
  [IO_TYPE_STRICT_UI] = "User Operator Panel Input (UI)",
  [IO_TYPE_STRICT_UO] = "User Operator Panel Output (UO)",
  [IO_TYPE_STRICT_WSI] = "Welding Stick Detect Input (WSI)",
  [IO_TYPE_STRICT_WSO] = "Welding Stick Detect Output (WSO)",
  [IO_TYPE_STRICT_F] = "Flag (F)",
  [IO_TYPE_STRICT_M] = "Marker (M)",
}

local gpio_types_autoclamping = {
  [IO_TYPE_AUTO_CLAMPED_NONE] = "None",
  [IO_TYPE_AUTO_CLAMPED_DO] = "Digital Output (DO)",
  [IO_TYPE_AUTO_CLAMPED_DI] = "Digital Input (DI)",
  [IO_TYPE_AUTO_CLAMPED_RO] = "Robot Output (RO)",
  [IO_TYPE_AUTO_CLAMPED_RI] = "Robot Input (RI)",
  [IO_TYPE_AUTO_CLAMPED_AO] = "Analog Output (AO)",
  [IO_TYPE_AUTO_CLAMPED_AI] = "Analog Input (AI)",
  [IO_TYPE_AUTO_CLAMPED_F] = "Flag Register (F)",
  [IO_TYPE_AUTO_CLAMPED_FLOAT] = "Float Register",
}

local gpio_command_types_autoclamping = {
  [GPIO_CMD_NONE] = "None",
  [GPIO_CMD_IO_CMD] = "I/O Cmd",
  [GPIO_CMD_IO_STATE] = "I/O State",
  [GPIO_CMD_NUM_REG_CMD] = "Num Reg Cmd",
  [GPIO_CMD_NUM_REG_STATE] = "Num Reg State",
}

local motion_control_types = {
  [MOTION_CONTROL_IO] = "I/O",
  [MOTION_CONTROL_MOTION_AND_IO] = "Motion And I/O",
}

local force_sensor_types = {
  [FORCE_SENSOR_UNSELECTED] = "Unselected",
  [FORCE_SENSOR_EMBEDDED] = "Embedded",
  [FORCE_SENSOR_EXTERNAL] = "External",
  [FORCE_SENSOR_UNAVAILABLE] = "Unavailable",
}

local force_sensor_resets = {
  [FORCE_SENSOR_RESET_NONE] = "Do Nothing",
  [FORCE_SENSOR_RESET_DO] = "Reset",
}

-- ==========================================
-- ProtoFields Setup
-- ==========================================

local f_pkt_type_to_robot = ProtoField.uint32(
  "fanuc_stream_motion.pkt_type_to_robot",
  "Packet Type (To Robot)",
  base.DEC,
  packet_types_to_robot
)
local f_pkt_type_from_robot = ProtoField.uint32(
  "fanuc_stream_motion.pkt_type_from_robot",
  "Packet Type (From Robot)",
  base.DEC,
  packet_types_from_robot
)
local f_version = ProtoField.uint32(
  "fanuc_stream_motion.version",
  "Version",
  base.DEC,
  protocol_versions
)
local f_seq_no =
  ProtoField.uint32("fanuc_stream_motion.seq_no", "Sequence No", base.DEC)
local f_status =
  ProtoField.uint8("fanuc_stream_motion.status", "Status", base.HEX)
local f_status_waiting = ProtoField.bool(
  "fanuc_stream_motion.status.waiting",
  "Waiting for Command Packet",
  8,
  nil,
  0x01
)
local f_status_received = ProtoField.bool(
  "fanuc_stream_motion.status.received",
  "Command Packet Received",
  8,
  nil,
  0x02
)
local f_status_ready = ProtoField.bool(
  "fanuc_stream_motion.status.ready",
  "System Ready",
  8,
  nil,
  0x04
)
local f_status_moving = ProtoField.bool(
  "fanuc_stream_motion.status.moving",
  "Robot Moving",
  8,
  nil,
  0x08
)
local f_status_frequency = ProtoField.uint8(
  "fanuc_stream_motion.status.frequency",
  "Output Frequency",
  base.DEC,
  nil,
  0xF0
)

local f_robot_status =
  ProtoField.uint8("fanuc_stream_motion.robot_status", "Robot Status", base.HEX)
local f_robot_status_error = ProtoField.bool(
  "fanuc_stream_motion.robot_status.error",
  "Error Status",
  8,
  nil,
  0x01
)
local f_robot_status_tp = ProtoField.bool(
  "fanuc_stream_motion.robot_status.tp",
  "Teach Pendant Enabled",
  8,
  nil,
  0x02
)
local f_robot_status_estop = ProtoField.bool(
  "fanuc_stream_motion.robot_status.estop",
  "Emergency Stopped",
  8,
  nil,
  0x04
)

local f_contact_stop = ProtoField.uint8(
  "fanuc_stream_motion.contact_stop_status",
  "Contact Stop Status",
  base.DEC,
  contact_stop_statuses
)

local f_read_io_type = ProtoField.uint8(
  "fanuc_stream_motion.read_io_type",
  "Read I/O Type",
  base.DEC,
  gpio_types_strict
)
local f_read_io_idx = ProtoField.uint16(
  "fanuc_stream_motion.read_io_idx",
  "Read I/O Index",
  base.DEC
)
local f_read_io_mask = ProtoField.uint16(
  "fanuc_stream_motion.read_io_mask",
  "Read I/O Mask",
  base.HEX
)
local f_read_io_value = ProtoField.uint16(
  "fanuc_stream_motion.read_io_value",
  "Read I/O Value",
  base.HEX
)

local f_write_io_type = ProtoField.uint8(
  "fanuc_stream_motion.write_io_type",
  "Write I/O Type",
  base.DEC,
  gpio_types_strict
)
local f_write_io_idx = ProtoField.uint16(
  "fanuc_stream_motion.write_io_idx",
  "Write I/O Index",
  base.DEC
)
local f_write_io_mask = ProtoField.uint16(
  "fanuc_stream_motion.write_io_mask",
  "Write I/O Mask",
  base.HEX
)
local f_write_io_value = ProtoField.uint16(
  "fanuc_stream_motion.write_io_value",
  "Write I/O Value",
  base.HEX
)

local f_time_stamp = ProtoField.uint32(
  "fanuc_stream_motion.time_stamp",
  "Time Stamp (ms)",
  base.DEC
)
local f_last_command = ProtoField.uint8(
  "fanuc_stream_motion.is_last_command",
  "Is Last Command",
  base.DEC,
  last_command_types
)
local f_data_type = ProtoField.uint8(
  "fanuc_stream_motion.data_type",
  "Data Type",
  base.DEC,
  command_space_types
)

local f_axis_number =
  ProtoField.uint32("fanuc_stream_motion.axis_number", "Axis Number", base.DEC)
local f_limit_type = ProtoField.uint32(
  "fanuc_stream_motion.limit_type",
  "Limit Type",
  base.DEC,
  limit_types
)
local f_v_max =
  ProtoField.uint32("fanuc_stream_motion.v_max", "V Max (mm/s)", base.DEC)
local f_intermediate_check_time = ProtoField.uint32(
  "fanuc_stream_motion.intermediate_check_time",
  "Intermediate Check Time (s)",
  base.DEC
)

local f_sampling_rate = ProtoField.uint32(
  "fanuc_stream_motion.sampling_rate",
  "Sampling Rate (ms)",
  base.DEC
)
local f_start_move = ProtoField.uint32(
  "fanuc_stream_motion.start_move",
  "Start Move Buffer Size",
  base.DEC
)
local f_available_version = ProtoField.uint32(
  "fanuc_stream_motion.available_version",
  "Available Version",
  base.DEC
)
local f_rob_status_use_tcp = ProtoField.uint32(
  "fanuc_stream_motion.rob_status_use_tcp",
  "Rob Status Use TCP",
  base.DEC,
  position_references
)

local f_do_motion_control = ProtoField.uint8(
  "fanuc_stream_motion.do_motion_control",
  "Do Motion Control",
  base.DEC,
  motion_control_types
)
local f_safety_scale =
  ProtoField.float("fanuc_stream_motion.safety_scale", "Safety Scale")

local f_force_sensor_type = ProtoField.uint32(
  "fanuc_stream_motion.force_sensor_type",
  "Force Sensor Type",
  base.DEC,
  force_sensor_types
)
local f_force_sensor_reset = ProtoField.uint32(
  "fanuc_stream_motion.force_sensor_reset",
  "Force Sensor Reset",
  base.DEC,
  force_sensor_resets
)

local f_limit_val_no_payload = ProtoField.float(
  "fanuc_stream_motion.limit_val_no_payload",
  "Limit Value No Payload"
)
local f_limit_val_max_payload = ProtoField.float(
  "fanuc_stream_motion.limit_val_max_payload",
  "Limit Value Max Payload"
)

local f_cartesian =
  ProtoField.float("fanuc_stream_motion.cartesian", "Cartesian Position")
local f_joint =
  ProtoField.float("fanuc_stream_motion.joint", "Joint Angle (deg)")
local f_motor_current =
  ProtoField.float("fanuc_stream_motion.motor_current", "Motor Current (A)")
local f_command_f =
  ProtoField.float("fanuc_stream_motion.command_f", "Command (Float)")
local f_command_d =
  ProtoField.double("fanuc_stream_motion.command_d", "Command (Double)")

local f_force = ProtoField.float(
  "fanuc_stream_motion.end_effector_force",
  "End Effector Force (N)"
)
local f_torque = ProtoField.float(
  "fanuc_stream_motion.end_effector_torque",
  "End Effector Torque (Nm)"
)

local f_io_command =
  ProtoField.bytes("fanuc_stream_motion.io_command", "I/O Command Data")
local f_io_status =
  ProtoField.bytes("fanuc_stream_motion.io_status", "I/O Status Data")

local f_gpio_cmd_type = ProtoField.uint32(
  "fanuc_stream_motion.gpio_config.command_type",
  "Command Type",
  base.DEC,
  gpio_command_types_autoclamping
)
local f_gpio_type = ProtoField.uint32(
  "fanuc_stream_motion.gpio_config.gpio_type",
  "GPIO Type",
  base.DEC,
  gpio_types_autoclamping
)
local f_gpio_start = ProtoField.uint32(
  "fanuc_stream_motion.gpio_config.start",
  "Start (1-based index)",
  base.DEC
)
local f_gpio_length = ProtoField.uint32(
  "fanuc_stream_motion.gpio_config.length",
  "Length",
  base.DEC
)

local f_gpio_result = ProtoField.uint32(
  "fanuc_stream_motion.gpio_result",
  "GPIO Set Result",
  base.DEC
)
local f_gpio_process_time_factor = ProtoField.uint32(
  "fanuc_stream_motion.gpio_process_time_factor",
  "GPIO Set Process Time Factor",
  base.DEC
)

fanuc_stream_motion_proto.fields = {
  f_pkt_type_to_robot,
  f_pkt_type_from_robot,
  f_version,
  f_seq_no,
  f_status,
  f_status_waiting,
  f_status_received,
  f_status_ready,
  f_status_moving,
  f_status_frequency,
  f_robot_status,
  f_robot_status_error,
  f_robot_status_tp,
  f_robot_status_estop,
  f_contact_stop,
  f_read_io_type,
  f_read_io_idx,
  f_read_io_mask,
  f_read_io_value,
  f_write_io_type,
  f_write_io_idx,
  f_write_io_mask,
  f_write_io_value,
  f_time_stamp,
  f_last_command,
  f_data_type,
  f_axis_number,
  f_limit_type,
  f_v_max,
  f_intermediate_check_time,
  f_sampling_rate,
  f_start_move,
  f_available_version,
  f_rob_status_use_tcp,
  f_do_motion_control,
  f_safety_scale,
  f_force_sensor_type,
  f_force_sensor_reset,
  f_limit_val_no_payload,
  f_limit_val_max_payload,
  f_cartesian,
  f_joint,
  f_motor_current,
  f_command_f,
  f_command_d,
  f_force,
  f_torque,
  f_io_command,
  f_io_status,
  f_gpio_cmd_type,
  f_gpio_type,
  f_gpio_start,
  f_gpio_length,
  f_gpio_result,
  f_gpio_process_time_factor,
}

local experts = {
  no_cmd_packet = ProtoExpert.new(
    "fanuc_stream_motion.expert.no_cmd_packet",
    "No command packet received",
    expert.group.PROTOCOL,
    expert.severity.WARN
  ),
  not_ready = ProtoExpert.new(
    "fanuc_stream_motion.expert.not_ready",
    "System is not ready",
    expert.group.PROTOCOL,
    expert.severity.ERROR
  ),
  contact_stop_non_collab = ProtoExpert.new(
    "fanuc_stream_motion.expert.contact_stop.non_collab",
    "Contact stop is Non-collaborative",
    expert.group.PROTOCOL,
    expert.severity.NOTE
  ),
  contact_stop_disabled = ProtoExpert.new(
    "fanuc_stream_motion.expert.contact_stop.disabled",
    "Contact stop is disabled",
    expert.group.PROTOCOL,
    expert.severity.NOTE
  ),
  contact_stop_escape = ProtoExpert.new(
    "fanuc_stream_motion.expert.contact_stop.escape",
    "Contact stop reports escape",
    expert.group.PROTOCOL,
    expert.severity.WARN
  ),
  contact_stop_stop = ProtoExpert.new(
    "fanuc_stream_motion.expert.contact_stop.stop",
    "Contact stop reports stop",
    expert.group.PROTOCOL,
    expert.severity.ERROR
  ),
  last_command = ProtoExpert.new(
    "fanuc_stream_motion.expert.last_command",
    "Last command in stream",
    expert.group.PROTOCOL,
    expert.severity.NOTE
  ),
  robot_error = ProtoExpert.new(
    "fanuc_stream_motion.expert.robot_error",
    "Robot reports error status",
    expert.group.PROTOCOL,
    expert.severity.ERROR
  ),
  robot_tp_enabled = ProtoExpert.new(
    "fanuc_stream_motion.expert.robot_tp_enabled",
    "Teach pendant is enabled",
    expert.group.PROTOCOL,
    expert.severity.ERROR
  ),
  robot_estop = ProtoExpert.new(
    "fanuc_stream_motion.expert.robot_estop",
    "Emergency stop is active",
    expert.group.PROTOCOL,
    expert.severity.ERROR
  ),
  safety_scale_reduced = ProtoExpert.new(
    "fanuc_stream_motion.expert.safety_scale_reduced",
    "Safety scale is reduced (< 1.0)",
    expert.group.PROTOCOL,
    expert.severity.WARN
  ),
}

fanuc_stream_motion_proto.experts = {
  experts.no_cmd_packet,
  experts.not_ready,
  experts.contact_stop_non_collab,
  experts.contact_stop_disabled,
  experts.contact_stop_escape,
  experts.contact_stop_stop,
  experts.last_command,
  experts.robot_error,
  experts.robot_tp_enabled,
  experts.robot_estop,
  experts.safety_scale_reduced,
}

-- ==========================================
-- Helper functions
-- ==========================================

-- Decode an array of axes.
local function parse_axis_array_field(
  tree,
  tvb,
  offset,
  field,
  title,
  labels,
  is_double,
  format_str
)
  local size = is_double and SZ_DOUBLE or SZ_FLOAT
  local total_size = MAX_AXES * size
  local array_tree = tree:add(tvb(offset, total_size), title)

  for i = 0, MAX_AXES - 1 do
    local range = tvb(offset + i * size, size)
    local val = range:float()
    array_tree
      :add(field, range, val)
      :set_text(string.format(format_str, labels[i + 1], val))
  end
  return offset + total_size
end

-- Parse the Cartesian position containing the x, y, z position in [mm], as well
-- as w, p, r angles in [deg] and the three extended axes as single precision
-- numbers.
local function parse_cartesian_position_fields(tree, tvb, offset)
  return parse_axis_array_field(
    tree,
    tvb,
    offset,
    f_cartesian,
    "Cartesian Position",
    CARTESIAN_LABELS,
    false,
    "%s: %.4f"
  )
end

-- Parse the joint angles in [deg] as well as the three extended axes as single
-- precision numbers.
local function parse_joint_angles_fields(tree, tvb, offset)
  return parse_axis_array_field(
    tree,
    tvb,
    offset,
    f_joint,
    "Joint Angles",
    JOINT_LABELS,
    false,
    "%s: %.4f"
  )
end

-- Parse the motor currents in [A] as single precision numbers.
local function parse_motor_currents_fields(tree, tvb, offset)
  return parse_axis_array_field(
    tree,
    tvb,
    offset,
    f_motor_current,
    "Motor Currents",
    JOINT_LABELS,
    false,
    "%s: %.4f A"
  )
end

-- Parse the command joint angles in [deg] as well as the three extended axes as
-- single precision numbers.
local function parse_command_sp_fields(tree, tvb, offset)
  return parse_axis_array_field(
    tree,
    tvb,
    offset,
    f_command_f,
    "Command (Float)",
    JOINT_LABELS,
    false,
    "%s: %.4f"
  )
end

-- Parse the command joint angles in [deg] as well as the three extended axes as
-- double precision numbers.
local function parse_command_dp_fields(tree, tvb, offset)
  return parse_axis_array_field(
    tree,
    tvb,
    offset,
    f_command_d,
    "Command (Double)",
    JOINT_LABELS,
    true,
    "%s: %.6f"
  )
end

-- Decode the last command field with expert info.
local function parse_last_command_field(subtree, tvb, offset)
  local val = tvb(offset, SZ_UINT8):uint()
  local item = subtree:add(f_last_command, tvb(offset, SZ_UINT8))
  if val == LAST_COMMAND_TRUE then
    item:add_proto_expert_info(experts.last_command)
  end
  return offset + SZ_UINT8
end

-- Parse the status byte.
local function parse_status_byte_field(tree, tvb, offset)
  local is_received = tvb(offset, SZ_UINT8):bitfield(6, 1) == 1
  local is_ready = tvb(offset, SZ_UINT8):bitfield(5, 1) == 1

  local status_tree = tree:add(f_status, tvb(offset, SZ_UINT8))
  status_tree:add(f_status_waiting, tvb(offset, SZ_UINT8))

  local received_item =
    status_tree:add(f_status_received, tvb(offset, SZ_UINT8))
  if not is_received then
    received_item:add_proto_expert_info(experts.no_cmd_packet)
  end

  local ready_item = status_tree:add(f_status_ready, tvb(offset, SZ_UINT8))
  if not is_ready then
    ready_item:add_proto_expert_info(experts.not_ready)
  end

  status_tree:add(f_status_moving, tvb(offset, SZ_UINT8))
  status_tree:add(f_status_frequency, tvb(offset, SZ_UINT8))

  return offset + SZ_UINT8
end

-- Parse the robot status byte.
local function parse_robot_status_field(tree, tvb, offset)
  local is_error = tvb(offset, SZ_UINT8):bitfield(7, 1) == 1
  local is_tp = tvb(offset, SZ_UINT8):bitfield(6, 1) == 1
  local is_estop = tvb(offset, SZ_UINT8):bitfield(5, 1) == 1

  local rstatus_tree = tree:add(f_robot_status, tvb(offset, SZ_UINT8))

  local error_item =
    rstatus_tree:add(f_robot_status_error, tvb(offset, SZ_UINT8))
  if is_error then
    error_item:add_proto_expert_info(experts.robot_error)
  end

  local tp_item = rstatus_tree:add(f_robot_status_tp, tvb(offset, SZ_UINT8))
  if is_tp then
    tp_item:add_proto_expert_info(experts.robot_tp_enabled)
  end

  local estop_item =
    rstatus_tree:add(f_robot_status_estop, tvb(offset, SZ_UINT8))
  if is_estop then
    estop_item:add_proto_expert_info(experts.robot_estop)
  end

  return offset + SZ_UINT8
end

-- ==========================================
-- Dissector helper functions
-- ==========================================

-- Check whether the packet was sent from the robot to the IPC or from the IPC
-- to the robot.
local function is_pkt_to_robot(pinfo)
  local port = pinfo.dst_port
  return (
    port == J519_PORT_1
    or port == J519_PORT_2
    or port == DEFAULT_J519_PORT
  )
end

-- ==========================================
-- Parsing functions: IPC to robot
-- ==========================================
-- The packet size is computed from the number of fields in the packet and their
-- size including the packet type field.

-- Parse strict status output start packet.
local function parse_strict_status_output_start_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_STRICT_STATUS_START = 2 * SZ_UINT32

  if length ~= SZ_STRICT_STATUS_START then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_STRICT_STATUS_START,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse strict command single precision packet.
local function parse_strict_cmd_sp_packet(subtree, tvb, offset, length)
  local SZ_STRICT_CMD_SP = 3 * SZ_UINT32
    + 2 * SZ_UINT8
    + 2 * SZ_UINT16
    + 2 * SZ_UINT8
    + 4 * SZ_UINT16
    + 9 * SZ_FLOAT

  if length ~= SZ_STRICT_CMD_SP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_STRICT_CMD_SP,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_last_command_field(subtree, tvb, offset)
  subtree:add(f_read_io_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_read_io_idx, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_read_io_mask, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_data_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_write_io_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_write_io_idx, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_write_io_mask, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_write_io_value, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(
    tvb(offset, SZ_UINT16),
    string.format("Unused: 0x%04X", tvb(offset, SZ_UINT16):uint())
  )
  offset = offset + SZ_UINT16
  return parse_command_sp_fields(subtree, tvb, offset)
end

-- Parse status output stop packet.
local function parse_status_output_stop_packet(subtree, tvb, offset, length)
  local SZ_STATUS_OUTPUT_STOP = 2 * SZ_UINT32

  if length ~= SZ_STATUS_OUTPUT_STOP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_STATUS_OUTPUT_STOP,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse limits get request packet.
local function parse_limits_get_request_packet(subtree, tvb, offset, length)
  local SZ_LIMITS_GET_REQ = 4 * SZ_UINT32

  if length ~= SZ_LIMITS_GET_REQ then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_LIMITS_GET_REQ,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_axis_number, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_limit_type, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse current command position request packet.
local function parse_current_cmd_pos_request_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_CURRENT_CMD_POS_REQ = 2 * SZ_UINT32

  if length ~= SZ_CURRENT_CMD_POS_REQ then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_CURRENT_CMD_POS_REQ,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse strict command double precision packet.
local function parse_strict_cmd_dp_packet(subtree, tvb, offset, length)
  local SZ_STRICT_CMD_DP = 3 * SZ_UINT32
    + 2 * SZ_UINT8
    + 2 * SZ_UINT16
    + 2 * SZ_UINT8
    + 4 * SZ_UINT16
    + 1 * SZ_UINT32
    + 9 * SZ_DOUBLE

  if length ~= SZ_STRICT_CMD_DP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_STRICT_CMD_DP,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_last_command_field(subtree, tvb, offset)
  subtree:add(f_read_io_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_read_io_idx, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_read_io_mask, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_data_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_write_io_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_write_io_idx, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_write_io_mask, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_write_io_value, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(
    tvb(offset, SZ_UINT16),
    string.format("Unused: 0x%04X", tvb(offset, SZ_UINT16):uint())
  )
  offset = offset + SZ_UINT16
  subtree:add(
    tvb(offset, SZ_UINT32),
    string.format("Unused: 0x%08X", tvb(offset, SZ_UINT32):uint())
  )
  offset = offset + SZ_UINT32
  return parse_command_dp_fields(subtree, tvb, offset)
end

-- Parse version get request packet.
local function parse_version_get_request_packet(subtree, tvb, offset, length)
  local SZ_VERSION_GET = 2 * SZ_UINT32

  if length ~= SZ_VERSION_GET then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_VERSION_GET,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse controller config get request packet.
local function parse_ctrl_config_get_request_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_CTRL_CONFIG = 7 * SZ_UINT32

  if length ~= SZ_CTRL_CONFIG then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_CTRL_CONFIG,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_sampling_rate, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_start_move, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_available_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_rob_status_use_tcp, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse controller config set request packet.
local function parse_ctrl_config_set_packet(subtree, tvb, offset, length)
  local SZ_CTRL_CONFIG = 7 * SZ_UINT32

  if length ~= SZ_CTRL_CONFIG then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_CTRL_CONFIG,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(
    tvb(offset, SZ_UINT32),
    string.format("Unused: 0x%08X", tvb(offset, SZ_UINT32):uint())
  )
  offset = offset + SZ_UINT32
  subtree:add(f_start_move, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(
    tvb(offset, SZ_UINT32),
    string.format("Unused: 0x%08X", tvb(offset, SZ_UINT32):uint())
  )
  offset = offset + SZ_UINT32
  subtree:add(f_rob_status_use_tcp, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse auto clamped status start packet.
local function parse_auto_clamped_status_start_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_AUTO_CLAMPED_STATUS_START = 2 * SZ_UINT32

  if length ~= SZ_AUTO_CLAMPED_STATUS_START then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_AUTO_CLAMPED_STATUS_START,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse auto clamped command packet.
local function parse_auto_clamped_cmd_packet(subtree, tvb, offset, length)
  local SZ_AUTO_CLAMPED_CMD = 3 * SZ_UINT32
    + 2 * SZ_UINT8
    + 1 * SZ_UINT16
    + 9 * SZ_DOUBLE
    + SZ_IO_BUFFER_AUTO_CLAMPED * SZ_UINT8

  if length ~= SZ_AUTO_CLAMPED_CMD then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_AUTO_CLAMPED_CMD,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_last_command_field(subtree, tvb, offset)
  subtree:add(f_do_motion_control, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(
    tvb(offset, SZ_UINT16),
    string.format("Unused: 0x%04X", tvb(offset, SZ_UINT16):uint())
  )
  offset = offset + SZ_UINT16
  offset = parse_command_dp_fields(subtree, tvb, offset)
  subtree:add(f_io_command, tvb(offset, SZ_IO_BUFFER_AUTO_CLAMPED))
  return offset + SZ_IO_BUFFER_AUTO_CLAMPED
end

-- Parse GPIO configuration set request packet.
local function parse_gpio_config_set_request_packet(
  subtree,
  tvb,
  offset,
  length
)
  local GPIO_CONFIG_COUNT = 32
  local SZ_GPIO_CONFIG_ITEM = 1 * SZ_INT32 + 3 * SZ_UINT32
  local SZ_GPIO_CONFIGS_ARRAY = GPIO_CONFIG_COUNT * SZ_GPIO_CONFIG_ITEM
  local SZ_GPIO_CONFIG_SET_REQ = 2 * SZ_UINT32 + SZ_GPIO_CONFIGS_ARRAY

  if length ~= SZ_GPIO_CONFIG_SET_REQ then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_GPIO_CONFIG_SET_REQ,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32

  local configs_tree =
    subtree:add(tvb(offset, SZ_GPIO_CONFIGS_ARRAY), "GPIO Configurations")
  for i = 0, GPIO_CONFIG_COUNT - 1 do
    local item_offset = offset + i * SZ_GPIO_CONFIG_ITEM
    local field_offset = item_offset
    local cmd_type = tvb(field_offset, SZ_UINT32):uint()
    field_offset = field_offset + SZ_UINT32
    local gpio_t = tvb(field_offset, SZ_UINT32):uint()
    field_offset = field_offset + SZ_UINT32
    local start_val = tvb(field_offset, SZ_UINT32):uint()
    field_offset = field_offset + SZ_UINT32
    local len_val = tvb(field_offset, SZ_UINT32):uint()

    if cmd_type ~= GPIO_CMD_NONE then
      local config_item = configs_tree:add(
        tvb(item_offset, SZ_GPIO_CONFIG_ITEM),
        string.format("Config [%d]", i)
      )
      local config_offset = item_offset
      config_item:add(f_gpio_cmd_type, tvb(config_offset, SZ_UINT32))
      config_offset = config_offset + SZ_UINT32
      config_item:add(f_gpio_type, tvb(config_offset, SZ_UINT32))
      config_offset = config_offset + SZ_UINT32
      config_item:add(f_gpio_start, tvb(config_offset, SZ_UINT32))
      config_offset = config_offset + SZ_UINT32
      config_item:add(f_gpio_length, tvb(config_offset, SZ_UINT32))
    end
  end
  return offset + SZ_GPIO_CONFIGS_ARRAY
end

-- Parse force sensor configuration set packet.
local function parse_force_sensor_config_set_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_FORCE_SENSOR_CONFIG_SET = 4 * SZ_UINT32

  if length ~= SZ_FORCE_SENSOR_CONFIG_SET then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_FORCE_SENSOR_CONFIG_SET,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_force_sensor_reset, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_force_sensor_type, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- ==========================================
-- Parsing functions: Robot to IPC
-- ==========================================
-- The packet size is computed from the number of fields in the packet and their
-- size including the packet type field.

-- Parse strict status output packet.
local function parse_strict_status_packet(subtree, tvb, offset, length)
  local SZ_STRICT_STATUS = 3 * SZ_UINT32
    + 2 * SZ_UINT8
    + 3 * SZ_UINT16
    + 28 * SZ_FLOAT

  if length ~= SZ_STRICT_STATUS then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_STRICT_STATUS,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_status_byte_field(subtree, tvb, offset)
  subtree:add(f_read_io_type, tvb(offset, SZ_UINT8))
  offset = offset + SZ_UINT8
  subtree:add(f_read_io_idx, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_read_io_mask, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_read_io_value, tvb(offset, SZ_UINT16))
  offset = offset + SZ_UINT16
  subtree:add(f_time_stamp, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_cartesian_position_fields(subtree, tvb, offset)
  offset = parse_joint_angles_fields(subtree, tvb, offset)
  return parse_motor_currents_fields(subtree, tvb, offset)
end

-- Parse limits get response packet.
local function parse_limits_get_response_packet(subtree, tvb, offset, length)
  local LIMIT_VALUES_COUNT = 20
  local SZ_LIMIT_VALUES_ARRAY = LIMIT_VALUES_COUNT * SZ_FLOAT
  local SZ_LIMITS_GET_RESP = 6 * SZ_UINT32 + 40 * SZ_FLOAT

  if length ~= SZ_LIMITS_GET_RESP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_LIMITS_GET_RESP,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_axis_number, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_limit_type, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_v_max, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_intermediate_check_time, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32

  local no_payload_tree =
    subtree:add(tvb(offset, SZ_LIMIT_VALUES_ARRAY), "Limit Value No Payload")
  for i = 0, LIMIT_VALUES_COUNT - 1 do
    local val = tvb(offset + i * SZ_FLOAT, SZ_FLOAT):float()
    no_payload_tree
      :add(f_limit_val_no_payload, tvb(offset + i * SZ_FLOAT, SZ_FLOAT), val)
      :set_text(string.format("Index %d: %.4f", i + 1, val))
  end
  offset = offset + SZ_LIMIT_VALUES_ARRAY

  local max_payload_tree =
    subtree:add(tvb(offset, SZ_LIMIT_VALUES_ARRAY), "Limit Value Max Payload")
  for i = 0, LIMIT_VALUES_COUNT - 1 do
    local val = tvb(offset + i * SZ_FLOAT, SZ_FLOAT):float()
    max_payload_tree
      :add(f_limit_val_max_payload, tvb(offset + i * SZ_FLOAT, SZ_FLOAT), val)
      :set_text(string.format("Index %d: %.4f", i + 1, val))
  end
  return offset + SZ_LIMIT_VALUES_ARRAY
end

-- Parse current command position response packet.
local function parse_current_cmd_pos_response_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_CURRENT_CMD_POS_RESP = 3 * SZ_UINT32 + 18 * SZ_FLOAT

  if length ~= SZ_CURRENT_CMD_POS_RESP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_CURRENT_CMD_POS_RESP,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_time_stamp, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_cartesian_position_fields(subtree, tvb, offset)
  return parse_joint_angles_fields(subtree, tvb, offset)
end

-- Parse version get response packet.
local function parse_version_get_response_packet(subtree, tvb, offset, length)
  local SZ_VERSION_GET = 2 * SZ_UINT32

  if length ~= SZ_VERSION_GET then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_VERSION_GET,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse controller configuration get response packet.
local function parse_ctrl_config_get_response_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_CTRL_CONFIG = 7 * SZ_UINT32

  if length ~= SZ_CTRL_CONFIG then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_CTRL_CONFIG,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_sampling_rate, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_start_move, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_available_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_rob_status_use_tcp, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse auto clamped status packet.
local function parse_auto_clamped_status_packet(subtree, tvb, offset, length)
  local SZ_AUTO_CLAMPED_STATUS = 3 * SZ_UINT32
    + 4 * SZ_UINT8
    + 29 * SZ_FLOAT
    + SZ_IO_BUFFER_AUTO_CLAMPED * SZ_UINT8

  if length ~= SZ_AUTO_CLAMPED_STATUS then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_AUTO_CLAMPED_STATUS,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_status_byte_field(subtree, tvb, offset)
  offset = parse_robot_status_field(subtree, tvb, offset)
  local contact_stop_val = tvb(offset, SZ_UINT8):uint()
  local contact_stop_item = subtree:add(f_contact_stop, tvb(offset, SZ_UINT8))
  if contact_stop_val == CONTACT_STOP_NON_COLLABORATIVE then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_non_collab)
  elseif contact_stop_val == CONTACT_STOP_DISABLED then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_disabled)
  elseif contact_stop_val == CONTACT_STOP_ESCAPE then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_escape)
  elseif contact_stop_val == CONTACT_STOP_STOP then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_stop)
  end
  offset = offset + SZ_UINT8
  subtree:add(
    tvb(offset, SZ_UINT8),
    string.format("Unused: 0x%02X", tvb(offset, SZ_UINT8):uint())
  )
  offset = offset + SZ_UINT8
  subtree:add(f_time_stamp, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_cartesian_position_fields(subtree, tvb, offset)
  offset = parse_joint_angles_fields(subtree, tvb, offset)
  offset = parse_motor_currents_fields(subtree, tvb, offset)
  local safety_scale_val = tvb(offset, SZ_FLOAT):float()
  local safety_scale_item = subtree:add(f_safety_scale, tvb(offset, SZ_FLOAT))
  if safety_scale_val < 1.0 then
    safety_scale_item:add_proto_expert_info(experts.safety_scale_reduced)
  end
  offset = offset + SZ_FLOAT
  subtree:add(f_io_status, tvb(offset, SZ_IO_BUFFER_AUTO_CLAMPED))
  return offset + SZ_IO_BUFFER_AUTO_CLAMPED
end

-- Parse GPIO configuration set response packet.
local function parse_gpio_config_set_response_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_GPIO_CONFIG_SET_RESP = 3 * SZ_UINT32

  if length ~= SZ_GPIO_CONFIG_SET_RESP then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_GPIO_CONFIG_SET_RESP,
        length
      )
    )
    return offset
  end

  subtree:add(f_gpio_result, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_gpio_process_time_factor, tvb(offset, SZ_UINT32))
  return offset + SZ_UINT32
end

-- Parse auto clamped status force packet.
local function parse_auto_clamped_status_force_packet(
  subtree,
  tvb,
  offset,
  length
)
  local SZ_AUTO_CLAMPED_STATUS_FORCE = 3 * SZ_UINT32
    + 4 * SZ_UINT8
    + 36 * SZ_FLOAT
    + SZ_IO_BUFFER_AUTO_CLAMPED * SZ_UINT8

  if length ~= SZ_AUTO_CLAMPED_STATUS_FORCE then
    subtree:add(
      string.format(
        "Error: Packet size mismatch (expected %d, got %d)",
        SZ_AUTO_CLAMPED_STATUS_FORCE,
        length
      )
    )
    return offset
  end

  subtree:add(f_version, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_seq_no, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_status_byte_field(subtree, tvb, offset)
  offset = parse_robot_status_field(subtree, tvb, offset)
  local contact_stop_val = tvb(offset, SZ_UINT8):uint()
  local contact_stop_item = subtree:add(f_contact_stop, tvb(offset, SZ_UINT8))
  if contact_stop_val == CONTACT_STOP_NON_COLLABORATIVE then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_non_collab)
  elseif contact_stop_val == CONTACT_STOP_DISABLED then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_disabled)
  elseif contact_stop_val == CONTACT_STOP_ESCAPE then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_escape)
  elseif contact_stop_val == CONTACT_STOP_STOP then
    contact_stop_item:add_proto_expert_info(experts.contact_stop_stop)
  end
  offset = offset + SZ_UINT8
  subtree:add(
    tvb(offset, SZ_UINT8),
    string.format("Unused: 0x%02X", tvb(offset, SZ_UINT8):uint())
  )
  offset = offset + SZ_UINT8
  subtree:add(f_time_stamp, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  offset = parse_cartesian_position_fields(subtree, tvb, offset)
  offset = parse_joint_angles_fields(subtree, tvb, offset)
  offset = parse_motor_currents_fields(subtree, tvb, offset)
  local safety_scale_val = tvb(offset, SZ_FLOAT):float()
  local safety_scale_item = subtree:add(f_safety_scale, tvb(offset, SZ_FLOAT))
  if safety_scale_val < 1.0 then
    safety_scale_item:add_proto_expert_info(experts.safety_scale_reduced)
  end
  offset = offset + SZ_FLOAT

  local force_tree =
    subtree:add(tvb(offset, 3 * SZ_FLOAT), "End Effector Force (x, y, z)")
  for i = 0, 2 do
    local val = tvb(offset + i * SZ_FLOAT, SZ_FLOAT):float()
    force_tree:add(f_force, tvb(offset + i * SZ_FLOAT, SZ_FLOAT), val):set_text(
      string.format(
        "Force %s: %.4f N",
        (i == 0 and "x" or (i == 1 and "y" or "z")),
        val
      )
    )
  end
  offset = offset + 3 * SZ_FLOAT

  local torque_tree =
    subtree:add(tvb(offset, 3 * SZ_FLOAT), "End Effector Torque (x, y, z)")
  for i = 0, 2 do
    local val = tvb(offset + i * SZ_FLOAT, SZ_FLOAT):float()
    torque_tree
      :add(f_torque, tvb(offset + i * SZ_FLOAT, SZ_FLOAT), val)
      :set_text(
        string.format(
          "Torque %s: %.4f Nm",
          (i == 0 and "x" or (i == 1 and "y" or "z")),
          val
        )
      )
  end
  offset = offset + 3 * SZ_FLOAT

  subtree:add(f_force_sensor_type, tvb(offset, SZ_UINT32))
  offset = offset + SZ_UINT32
  subtree:add(f_io_status, tvb(offset, SZ_IO_BUFFER_AUTO_CLAMPED))
  return offset + SZ_IO_BUFFER_AUTO_CLAMPED
end

-- ==========================================
-- Switch maps for packet parsers
-- ==========================================

local parsers_to_robot = {
  [PKT_STRICT_STATUS] = parse_strict_status_output_start_packet,
  [PKT_STRICT_CMD_SP] = parse_strict_cmd_sp_packet,
  [PKT_STATUS_OUTPUT_STOP] = parse_status_output_stop_packet,
  [PKT_LIMITS_GET] = parse_limits_get_request_packet,
  [PKT_CURRENT_CMD_POS] = parse_current_cmd_pos_request_packet,
  [PKT_STRICT_CMD_DP] = parse_strict_cmd_dp_packet,
  [PKT_VERSION_GET] = parse_version_get_request_packet,
  [PKT_CTRL_CONFIG_GET] = parse_ctrl_config_get_request_packet,
  [PKT_CTRL_CONFIG_SET] = parse_ctrl_config_set_packet,
  [PKT_AUTO_CLAMPED_STATUS_START] = parse_auto_clamped_status_start_packet,
  [PKT_AUTO_CLAMPED_CMD] = parse_auto_clamped_cmd_packet,
  [PKT_AUTO_CLAMPED_GPIO_CONFIG_SET] = parse_gpio_config_set_request_packet,
  [PKT_AUTO_CLAMPED_FORCE_SENSOR_CONFIG_SET] = parse_force_sensor_config_set_packet,
}

local parsers_from_robot = {
  [PKT_STRICT_STATUS] = parse_strict_status_packet,
  [PKT_LIMITS_GET] = parse_limits_get_response_packet,
  [PKT_CURRENT_CMD_POS] = parse_current_cmd_pos_response_packet,
  [PKT_VERSION_GET] = parse_version_get_response_packet,
  [PKT_CTRL_CONFIG_GET] = parse_ctrl_config_get_response_packet,
  [PKT_AUTO_CLAMPED_STATUS] = parse_auto_clamped_status_packet,
  [PKT_AUTO_CLAMPED_GPIO_CONFIG_SET] = parse_gpio_config_set_response_packet,
  [PKT_AUTO_CLAMPED_STATUS_FORCE] = parse_auto_clamped_status_force_packet,
}

-- ==========================================
-- Dissector function
-- ==========================================

function fanuc_stream_motion_proto.dissector(tvb, pinfo, tree)
  local length = tvb:len()
  if length < SZ_UINT32 then
    return
  end

  pinfo.cols.protocol = "FANUC Stream Motion"

  local offset = 0
  local pkt_type_val = tvb(offset, SZ_UINT32):uint()
  local to_robot = is_pkt_to_robot(pinfo)

  local packet_name = "Unknown"
  local parser = nil

  if to_robot then
    packet_name = packet_types_to_robot[pkt_type_val] or "Unknown Request"
    parser = parsers_to_robot[pkt_type_val]
  else
    packet_name = packet_types_from_robot[pkt_type_val] or "Unknown Response"
    parser = parsers_from_robot[pkt_type_val]
  end

  pinfo.cols.info = packet_name

  local subtree = tree:add(
    fanuc_stream_motion_proto,
    tvb(),
    "FANUC Stream Motion (" .. packet_name .. ")"
  )
  if to_robot then
    subtree:add(f_pkt_type_to_robot, tvb(offset, SZ_UINT32))
  else
    subtree:add(f_pkt_type_from_robot, tvb(offset, SZ_UINT32))
  end
  offset = offset + SZ_UINT32

  if parser then
    -- We are passing the entire packet including the packet type to the parser.
    offset = parser(subtree, tvb, offset, length)
  else
    subtree:add(
      string.format("Error: Unsupported packet type (%d)", pkt_type_val)
    )
  end

  if offset < length then
    subtree:add(tvb(offset, length - offset), "Trailing Bytes / Payload")
  end
end

-- ==========================================
-- Dissector preferences and registration
-- ==========================================

fanuc_stream_motion_proto.prefs.udp_ports = Pref.range(
  "UDP Ports",
  DEFAULT_PORTS_RANGE,
  "UDP ports to dissect as FANUC Stream Motion (default: "
    .. DEFAULT_PORTS_RANGE
    .. ")",
  65535
)

function fanuc_stream_motion_proto.init()
  local udp_table = DissectorTable.get("udp.port")
  udp_table:add(
    fanuc_stream_motion_proto.prefs.udp_ports,
    fanuc_stream_motion_proto
  )
end
