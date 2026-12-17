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
# Standalone ICON

Runs **ICON** outside Kubernetes without the Intrinsic platform using
`scene_object_world_adapter_main`, a standalone `ObjectWorldService` server that
loads and serves a `.gzf` world file.

## 1. What ICON Needs to Run Standalone

In a full Intrinsic Core deployment, ICON and each Hardware Module (HWM) run in
`k3s` pods behind Envoy (`localhost:17080`) and read a mounted binary
`RuntimeContext` (`/etc/intrinsic/runtime_config.pb`). When running standalone,
you launch three local binaries directly with static `127.0.0.1:<port>`
addresses and unwrapped `.pbtxt` configurations (plain `IconMainConfig` or
`HardwareModuleConfig` textproto files, not wrapped in `google.protobuf.Any`):

-   `scene_object_world_adapter_main`
-   The robot's HWM binary (for example, `kuka_rsi_hal_module_main` or
    `loopback_hardware_module_main`)
-   `generic_icon_machine_server`

ICON's external dependencies and what you must provide standalone:

| External Dependency | Transport | Required Standalone? | Standalone Setup |
| :--- | :--- | :--- | :--- |
| **`intrinsic_proto.world.ObjectWorldService`** | gRPC (startup) | Yes, for parts reading kinematics and limits from World | Run `scene_object_world_adapter_main` and point `intrinsic_runtime.interfaces` at `127.0.0.1:10000` |
| **Hardware Modules (HWMs)** | Local shared memory (`/tmp/intrinsic_icon` + `/dev/shm`) | Yes | Run the HWM binary directly on the same machine |
| **`intrinsic_proto.geometry.GeometryService`** | gRPC | Only if real-time self-collision checking is enabled | Omit or remove from `intrinsic_runtime.interfaces`; disable checking by leaving `HalArmPartConfig.check_collisions` unset or `false` |
| **`intrinsic_proto.data_logger.DataLogger`** | gRPC | No | Omit or remove from `intrinsic_runtime.interfaces` and pass `--logger_connection_timeout=0s` to HWMs |
| **`intrinsic_proto.resources.ResourceRegistry`** | gRPC (lazy) | No | Omit or remove from `intrinsic_runtime.interfaces`; only used by auto-configuration RPCs |
| **Zenoh Pub/Sub** | Pub/Sub | No | No configuration or Zenoh router needed; both ICON and HWMs continue cleanly without one |

To connect clients (`IconApi`, `JoggingService`, `GPIOService`) to ICON in
standalone mode, point `inctl icon` or `icon_api.Client` straight at
`127.0.0.1:8128` over gRPC without an `x-resource-instance-name` header.

Key standalone notes:

-   **Startup-only world dependency**: ICON queries `ObjectWorldService` at
    startup (`ListWorlds`, `GetWorld`, `ListObjects`, `GetObject` /
    `GetKinematicObject`) to build kinematic chains and load joint application
    and system limits; it does not call World inside the real-time loop. Because
    of this, `scene_object_world_adapter_main` does not need real-time
    scheduling and cannot add jitter to the control loop, and runtime world
    edits after startup are not reflected in ICON.
-   **Disable cluster fallback dialing**: Always pass
    `--nouse_runtime_asset_fallback` to `generic_icon_machine_server`. Fallback
    dialing only triggers for services missing from
    `intrinsic_runtime.interfaces`: because `ObjectWorldService` is listed there
    explicitly, ICON still dials `127.0.0.1:10000`, whereas omitted optional
    services (`DataLogger`, `GeometryService`) would otherwise dial
    `istio-ingressgateway.app-ingress.svc.cluster.local:80` and stall on
    timeouts.
-   **Hardware-specific exceptions**: Standard robot drivers (such as KUKA RSI
    and Universal Robots) require no extra platform gRPC services. EtherCAT HWMs
    additionally consume fieldbus configuration and device services, so
    standalone mode currently targets drivers without those dependencies or
    loopback HWMs.
-   **Gazebo simulation**: Standalone Gazebo is not currently supported here. In
    simulation, ICON runs a generic simulated HWM
    ([`GazeboHardwareModule`][gazebo-hwm]) inside `gzserver` via the
    [`HardwareModuleLauncher`][hardware-module-launcher] plugin over shared
    memory, while [`gazebo_hwm_stub`][gazebo-hwm-stub] is a separate stub binary
    that forwards `ServiceState` RPCs and cluster-DNS connections to the Gazebo
    container. Running Gazebo standalone would require starting `gzserver` with
    those plugins and the platform services they expect (such as
    `AssetInstances`, plus `GeometryService` when real-time self-collision
    checking is enabled).

## 2. RTPC and Real-Time Linux Setup

For OS prerequisites (real-time patched Ubuntu, Bazelisk, and `inctl`), follow
the official [Intrinsic Core Getting Started Guide][getting-started] (you can
skip the `k3s` and `intrinsic-base` deployment steps if you only plan to run
ICON standalone).

### Base Real-Time Kernel and Core Isolation

Follow the
[Robot Bringup Real-Time Host Configuration][robot-bringup-rt] guide and run
[`intrinsic_runtime/setup_realtime.sh`][setup-realtime-sh] on the RTPC, then
reboot:

```sh
sudo IOC_RT_CORES=1 IOC_RT_NIC=enp1s0 \
  ~/intrinsic-core/intrinsic_runtime/setup_realtime.sh
sudo reboot
```

Replace `enp1s0` with your robot-facing Ethernet interface (or omit
`IOC_RT_NIC` if you do not want NIC IRQ pinning). Before running, disable
Hyper-Threading / SMT in BIOS (`setup_realtime.sh` checks
`/sys/devices/system/cpu/smt/active` and aborts if enabled). The script
installs `ubuntu-realtime` (`PREEMPT_RT`) and `tuned`, writes static GRUB core
isolation flags (`isolcpus`, `rcu_nocbs`, `irqaffinity`, `intel_pstate=disable`,
`nosoftlockup`), pins `systemd` to housekeeping cores (the remaining non-isolated
CPU cores reserved for the OS and non-real-time processes), masks
`power-profiles-daemon`, and activates the `intrinsic-realtime` `tuned` profile.

-   **If `k3s` is not installed**: `setup_realtime.sh` runs
    `kubectl label nodes` as its very last step and exits with an error when
    `k3s` is absent. All kernel, GRUB, `systemd`, and `tuned` changes are
    already written before that step, so rebooting activates real-time mode
    normally.
-   **Fallback without `rcu_nocbs` or on non-RT machines**: By default, ICON
    and HWMs read isolated cores from `rcu_nocbs` in `/proc/cmdline`. If
    `rcu_nocbs` is unset, configure `realtime_cores` in `HardwareModuleConfig`
    and `realtime_core_override` (must be `> 0`) in `IconMainConfig`. On non-RT
    development machines, pass `--norealtime` to the HWM and `--non_realtime` to
    ICON.

### Additional Steps for Non-Container Standalone Runs

Because standalone binaries run directly as your Linux user without container
capabilities (`CAP_SYS_NICE`, `CAP_IPC_LOCK`) or container-managed mounts, also
configure the following once on the RTPC:

1.   **Memory locking and real-time priority limits**: ICON and hardware
     modules lock memory pages (`mlockall`) at startup even in non-real-time
     mode, and real-time loops run under `SCHED_FIFO` (priority `45`). Create
     `/etc/security/limits.d/99-intrinsic-rt.conf` for your user (replace
     `<user>` with your Linux username):

     ```text
     <user>  soft  memlock  unlimited
     <user>  hard  memlock  unlimited
     <user>  soft  rtprio   99
     <user>  hard  rtprio   99
     ```

     Log out and back in so PAM applies the limits, verify `ulimit -l`
     (`unlimited`) and `ulimit -r` (`99`), and restart the Bazel server so it
     inherits them:

     ```sh
     bazel shutdown
     ```

2.   **Shared-memory socket directory**: ICON creates `/tmp/intrinsic_icon`
     automatically on startup if it does not exist, and places Unix domain
     sockets there. You only need to transfer ownership to your user if a
     previous root or container run already created it:

     ```sh
     sudo chown -R "$USER:$USER" /tmp/intrinsic_icon
     ```

3.   **Localhost proxy bypass**: Set `no_proxy=localhost,127.0.0.1` and
     `no_grpc_proxy=localhost,127.0.0.1` so local gRPC traffic bypasses any host
     HTTP/gRPC proxy (an intermediary configured via environment variables such
     as `http_proxy` or `grpc_proxy` that would otherwise intercept outbound
     connections; see the [gRPC environment variables
     reference][grpc-env-vars]). These variables are already set on the
     `examples/BUILD` launcher targets.

## 3. Running on Real Hardware (KUKA KR 6 R900-2 via RSI + EKI)

For KUKA controller provisioning (WorkVisual `.kop` packages, RSI XML, and
physical I/O loopback wiring on indices `421-423`), see the official
[KUKA RSI Setup Guide][kuka-rsi-setup].

The `//intrinsic_control/intrinsic/icon/standalone/examples:run_kuka_rsi`
target starts three binaries:

-   `//intrinsic_control/intrinsic/icon/standalone:scene_object_world_adapter_main`
    (serves the world on `127.0.0.1:10000`)
-   `//intrinsic_control/intrinsic/icon/hardware_modules/kuka_rsi:kuka_rsi_hal_module_main`
    (`--realtime`, using `examples/kuka_rsi_hwm_config.pbtxt`)
-   `//intrinsic_control/intrinsic/icon/server:generic_icon_machine_server`
    (listens on port `8128`, real-time mode, using
    `examples/kuka_rsi_icon_config.pbtxt`)

### Network Setup

The checked-in `examples/kuka_rsi_hwm_config.pbtxt` uses two `/24` subnets:

-   **RSI (UDP)**: RTPC listens on `192.170.10.123:5852` (`local_rsi_host` and
    `local_rsi_port`).
-   **EKI (TCP)**: RTPC connects to the KRC's KLI (KUKA Line Interface, the
    controller Ethernet interface) at `192.170.11.122:54600` and `54601`, where
    EKI (Ethernet KRL Interface, the TCP protocol running over KLI) listens
    (`eki_status_client_params` and `eki_control_client_params`).

If RSI and EKI share one robot Ethernet interface on the RTPC (for example
`enp1s0`), configure an address on both subnets:

```sh
sudo ip addr add 192.170.10.123/24 dev enp1s0
sudo ip addr add 192.170.11.123/24 dev enp1s0
```

Skip whichever IP address is already assigned, replace `enp1s0` with your NIC
name from `ip addr`, and persist the addresses with Netplan as shown in the
[KUKA RSI Setup Guide][kuka-rsi-setup] if desired.

### Hardware Configuration Checks

Before launching on physical hardware:

1.   Check `examples/kuka_rsi_hwm_config.pbtxt` (or point the launcher at your
     own copy):
     -   `local_rsi_host` and `local_rsi_port` must match the RTPC destination
         in the KRC RSI XML.
     -   `eki_status_client_params` and `eki_control_client_params` must match
         the KRC KLI IP address and EKI TCP ports.
     -   `digital_input_names` and `digital_output_names` counts must match the
         `<DigIn>` (`DigIn.DI1`, ...) and `<DigOut>` (`DigOut.DO1`, ...) tags in
         the KRC RSI XML (`KukaRsiHwModule` faults on a count mismatch).
2.   To run in teach-pendant mode without EKI, remove `eki_status_client_params`
     and `eki_control_client_params`, add `teach_pendant_client_params {}`, and
     step `RSI_MC` to `RSI_MOVECORR()` on the KUKA teach pendant after starting
     the launcher.
3.   Payload: `scene_object_world_adapter_main` leaves `mounted_payload` unset,
     so `KukaRsiHwModule` keeps the tool payload already configured on the KRC.

### Launch

```sh
bazel run //intrinsic_control/intrinsic/icon/standalone/examples:run_kuka_rsi
```

Once running, inspect shared-memory interfaces or clear faults, enable, and jog
the robot with `inctl` (Section 6) or the Python SDK (Section 7).

## 4. Running Another Hardware Module Standalone

Any ICON `hardware_module_binary` without extra platform service dependencies
can run standalone using the same three processes:

1.   **Compose and serve a `.gzf` world**: Define a `scene_object_world` target
     (from `//intrinsic/world/tools:scene_object_world.bzl`) mapping
     each robot instance name (for example `"robot"`) to its `SceneObject`
     target, modeled after `kuka_kr6_test_world` in `BUILD`. Because
     `scene_object_world` currently requires `testonly = True`, mark the world
     and launcher targets `testonly = True` as well. Run
     `scene_object_world_adapter_main` with `--world_gzf_file=<world.gzf>`,
     `--world_id=world`, and `--listen_address=127.0.0.1:10000`.
2.   **Provide an unwrapped `HardwareModuleConfig` and launch the HWM**: Start
     from the robot's existing unwrapped `HardwareModuleConfig` textproto, set
     its controller connection fields, and pass
     `--module_config_file=<hwm_config.pbtxt>`, `--realtime` (or `--norealtime`),
     and `--logger_connection_timeout=0s` to the HWM binary.
3.   **Provide an unwrapped `IconMainConfig`**: Start from the robot's existing
     mainloop configuration (unwrapping any outer `google.protobuf.Any` wrapper)
     and add `grpc://intrinsic_proto.world.ObjectWorldService` pointing to
     `127.0.0.1:10000` under `intrinsic_runtime.interfaces` (see
     `examples/kuka_rsi_icon_config.pbtxt`). Align `world_id` with `--world_id`,
     match `hardware_resource_name`, `kinematics_model_name`, and any
     `world_robot_collection_name` to the `scene_object_world` key, and match
     `control_frequency_hz`, `hardware_module_names`, and
     `hardware_module_that_drives_clock` to the HWM.
4.   **Launch the ICON server**: Run
     `//intrinsic_control/intrinsic/icon/server:generic_icon_machine_server`
     with `--config_pbtxt_file=<icon_config.pbtxt>`, `--icon_server_port=8128`,
     `--resource_id=robot`, and `--nouse_runtime_asset_fallback` (add
     `--non_realtime` on non-RT machines). Start the three binaries in separate
     terminals or group them in a `multirun` target like `run_kuka_rsi` in
     `examples/BUILD`.

### Universal Robots (UR5e) Caveats

For controller setup (Remote Control, RTDE/Dashboard services, and disabling
Ethernet fieldbuses), see the [Universal Robots Setup Guide][ur-setup]. A UR5e
standalone setup uses
`//intrinsic_control/intrinsic/icon/hardware_modules/universal_robots:ur_module_main`
(`ur_module` at `500` Hz) with
`default_config_with_scene_object.pbtxt` and
`intrinsic_control/intrinsic/icon/machines/rtcl_ur/generic_ur_hal_mainloop.config.pbtxt`
as starting points. Two gaps currently prevent a checked-in UR5e target here:

-   `//intrinsic_control/intrinsic/models/robot_definitions/ur:ur5e_scene_object`
    is not yet visible to `standalone/examples`.
-   Outside its container image, `ur_module` reads
    `UniversalRobotsModule::Config::script_file_path` directly from
    `/data/resources/external_control.urscript` instead of resolving it through
    Bazel runfiles.

### Onboarding an Unsupported Robot

If your robot does not yet have a native ICON hardware module in Intrinsic Core:

-   **Bridge an existing `ros2_control` driver**: Use
    [`icon-hwm-controller`][icon-hwm-controller] (walked through in the
    [ROS 2 `ros2_control` Bridge Tutorial][ros2-bridge-tutorial]) to connect a
    `ros2_control` robot driver to ICON over shared-memory IPC.
-   **Write a native ICON hardware module**: Follow the
    [ICON Custom Hardware Module Guide][custom-hwm-guide] to implement a C++
    `HardwareModuleInterface` driver, and see
    [Custom Asset Creation (Hardware)][custom-hardware-asset] for authoring an
    SDFormat model from CAD.

## 5. Local Loopback (No Robot Hardware)

To verify standalone ICON without physical hardware, launch the KUKA KR 6
R900-2 world adapter (`127.0.0.1:10000`, object `robot`),
`loopback_hardware_module_main` (`--norealtime`), and
`generic_icon_machine_server` (`:8128`, `--non_realtime`):

```sh
bazel run //intrinsic_control/intrinsic/icon/standalone/examples:run_kuka_loopback
```

This uses `examples/kuka_loopback_hwm_config.pbtxt` and
`examples/kuka_loopback_icon_config.pbtxt`.

## 6. Interfacing with `inctl`

Run `inctl icon` directly against standalone ICON on `127.0.0.1:8128` without
Kubernetes ingress, authentication, or `--instance_name`:

```sh
inctl icon status --address=127.0.0.1:8128
inctl icon list-parts --address=127.0.0.1:8128
inctl icon list-actions --address=127.0.0.1:8128
inctl icon config --address=127.0.0.1:8128
inctl icon clear-faults --address=127.0.0.1:8128
inctl icon enable --address=127.0.0.1:8128
inctl icon disable --address=127.0.0.1:8128
```

Or run `inctl` from source via Bazel:

```sh
bazel run //intrinsic_sdk/intrinsic/tools/inctl:inctl -- \
  icon status --address=127.0.0.1:8128
```

For ICON operational states and troubleshooting faults or interactive jogging
with `inctl`, see the [ICON Introduction][icon-intro] and the
[Jog the Robot Tutorial][jog-the-robot].

### Inspecting Hardware Module Interfaces

To inspect live shared-memory interfaces advertised by any running HWM (KUKA,
UR, or loopback):

```sh
bazel run //intrinsic_control/intrinsic/icon/hal/tools:hardware_module_introspection -- --print_only
```

## 7. Interfacing with the Python SDK

Connect directly to `127.0.0.1:8128` using `icon_api`:

```python
from intrinsic.icon.python import create_action_utils
from intrinsic.icon.python import icon_api

client = icon_api.Client.connect(grpc_host="127.0.0.1", grpc_port=8128)
print(client.list_parts())
print(client.get_operational_status())

client.clear_faults()
client.enable()

with client.start_session(["arm"]) as session:
  action = create_action_utils.create_point_to_point_move_action(
      action_id=1,
      joint_position_part_name="arm",
      goal_position=[0.0, -1.57, 1.57, 0.0, 0.0, 0.0],
  )
  done_signal = session.add_action_sequence([action])
  session.start_action_and_wait(action, done_signal)
```

For more on parts, sessions, actions, and sensor-driven reactions, see the
[ICON Introduction][icon-intro], the
[ICON Client API Tutorial][icon-client-api], and [`icon_api.py`][icon-api-py].

## 8. Tests

Runs the standalone world adapter unit test
(`scene_object_world_adapter_test`) and hermetic end-to-end integration tests
built on `StandaloneIconTestFixture` for the loopback stack
(`kuka_loopback_integration_test`) and the KUKA RSI hardware module against the
UDP `kuka_rsi_loopback` simulator (`kuka_rsi_integration_test`), with no
physical robot or Kubernetes cluster required:

```sh
bazel test //intrinsic_control/intrinsic/icon/standalone/...
```

[custom-hardware-asset]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/custom_asset_creation_hardware.md
[custom-hwm-guide]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/interactive_tutorials/icon/hardware_modules/custom_hardware_modules.md
[gazebo-hwm]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/intrinsic/simulation/gazebo/plugins/gazebo_hwm.h
[gazebo-hwm-stub]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/intrinsic_control/intrinsic/icon/hardware_modules/gazebo_hwm_stub/gazebo_hwm_stub_main.cc
[getting-started]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/getting_started.md
[grpc-env-vars]: https://github.com/grpc/grpc/blob/master/doc/environment_variables.md
[hardware-module-launcher]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/intrinsic/simulation/gazebo/plugins/hardware_module_launcher.h
[icon-api-py]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/intrinsic_control/intrinsic/icon/python/icon_api.py
[icon-client-api]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/interactive_tutorials/icon/client_api/move_to_contact_tutorial.md
[icon-hwm-controller]: https://github.com/intrinsic-ai/icon-hwm-controller
[icon-intro]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/interactive_tutorials/icon/icon_introduction/icon_introduction.md
[jog-the-robot]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/jog_the_robot.md
[kuka-rsi-setup]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/guides/commission_solution/set_up_robot/kuka_rsi_setup.md
[robot-bringup-rt]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/interactive_tutorials/icon/robot_bringup.md#real-time-host-configuration-intrinsic-core-only
[ros2-bridge-tutorial]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/learn/tutorials/interactive_tutorials/icon/ros2_bridge_tutorial.md
[setup-realtime-sh]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/intrinsic_runtime/setup_realtime.sh
[ur-setup]: https://github.com/intrinsic-ai/intrinsic-core/blob/main/developer_resources/guides/commission_solution/set_up_robot/universal_robots_setup.md
