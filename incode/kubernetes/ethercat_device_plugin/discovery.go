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

package main

import (
	"bufio"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"syscall"

	pluginapi "k8s.io/kubelet/pkg/apis/deviceplugin/v1beta1"
)

const (
	// etherlabResourceName is the Kubernetes extended resource advertised for IgH EtherLab main-devices.
	etherlabResourceName = "etherlab.intrinsic.ai/ethercat-main-device"
	// etherlabSocketName is the unix socket filename inside pluginapi.DevicePluginPath.
	etherlabSocketName = "etherlab-main-device.sock"

	// defaultDevDir is the host device directory watched for EtherCAT nodes.
	defaultDevDir = "/dev"
	// defaultProcDevicesPath is the kernel device major table used to validate /dev/EtherCAT* nodes.
	defaultProcDevicesPath = "/proc/devices"
	// procEtherCATDriverName is the character device driver name registered by IgH ec_master.
	procEtherCATDriverName = "EtherCAT"
)

var etherCATNameRegexp = regexp.MustCompile(`^EtherCAT([0-9]+)$`)

// mainDevice describes one verified host EtherLab character device (/dev/EtherCAT<index>).
//
// Note: index records the kernel main-device index for deterministic ordering and future per-index
// resource extensibility. Under the current pooled resource
// (etherlab.intrinsic.ai/ethercat-main-device), slot-* IDs advertised to Kubelet carry NO physical
// main-device index meaning; see slotID and Allocate.
type mainDevice struct {
	index int
	path  string
}

// statFunc inspects a candidate device path and reports whether it is a non-symlink character
// device along with its Linux device major number.
type statFunc func(path string) (isCharDevice bool, major uint32, err error)

// newEtherlabPluginSpec returns the pluginSpec for host IgH EtherLab /dev/EtherCAT* devices.
func newEtherlabPluginSpec() pluginSpec {
	return pluginSpec{
		name:         "etherlab",
		resourceName: etherlabResourceName,
		socketName:   etherlabSocketName,
		matchDevFile: func(base string) bool {
			return strings.HasPrefix(base, procEtherCATDriverName)
		},
		discoverFn: func(cfg pluginConfig) (deviceSnapshot, error) {
			mainDevices, err := discoverMainDevices(cfg.devDir, cfg.procDevicesPath, cfg.statFn)
			if err != nil {
				return deviceSnapshot{}, err
			}
			slots := make([]*pluginapi.Device, 0, len(mainDevices))
			specs := make([]*pluginapi.DeviceSpec, 0, len(mainDevices))
			sigParts := make([]string, 0, len(mainDevices))
			for i, m := range mainDevices {
				// Emit opaque slot-* capacity tokens; slotID carries no physical /dev/EtherCAT<N> binding.
				slots = append(slots, &pluginapi.Device{
					ID:     slotID(i),
					Health: pluginapi.Healthy,
				})
				specs = append(specs, &pluginapi.DeviceSpec{
					HostPath:      m.path,
					ContainerPath: m.path,
					Permissions:   "rw",
				})
				sigParts = append(sigParts, m.path)
			}
			return deviceSnapshot{
				slots:     slots,
				specs:     specs,
				signature: strings.Join(sigParts, "\n"),
			}, nil
		},
	}
}

// slotID returns the opaque Kubelet device ID for slotIdx ("slot-0", "slot-1", ...).
//
// IMPORTANT: Slot IDs are pure unit-count capacity tokens and carry NO physical main-device index
// meaning. "slot-0" does NOT map to /dev/EtherCAT0, and "slot-1" does NOT map to /dev/EtherCAT1.
// Physical main-device selection is controlled exclusively by
// EtherLabModuleConfig.main_device_index inside the HWM pod, and Allocate injects all live
// /dev/EtherCAT* devices regardless of which opaque slot-* IDs Kubelet assigns.
func slotID(slotIdx int) string {
	return fmt.Sprintf("slot-%d", slotIdx)
}

// linuxDevMajor decodes the major number from a Linux dev_t (syscall.Stat_t.Rdev).
//
// Implemented directly using the kernel/glibc gnu_dev_major bit layout so IOC Core builds do not
// depend on @org_golang_x_sys//unix (which is stripped from IOC Core in MODULE.bazel).
func linuxDevMajor(rdev uint64) uint32 {
	return uint32((rdev>>8)&0xfff) | (uint32(rdev>>32) &^ uint32(0xfff))
}

// lstatCharDevice validates a host path with os.Lstat (never following symlinks) and returns its
// character-device status and major number.
func lstatCharDevice(path string) (bool, uint32, error) {
	info, err := os.Lstat(path)
	if err != nil {
		return false, 0, err
	}
	mode := info.Mode()
	// Reject symlinks explicitly so an untrusted link under /dev cannot trick Allocate() into
	// exposing an unrelated device node.
	if mode&os.ModeSymlink != 0 {
		return false, 0, nil
	}
	if mode&os.ModeDevice == 0 || mode&os.ModeCharDevice == 0 {
		return false, 0, nil
	}
	stat, ok := info.Sys().(*syscall.Stat_t)
	if !ok {
		return false, 0, fmt.Errorf("unexpected sys stat type %T for %s", info.Sys(), path)
	}
	return true, linuxDevMajor(uint64(stat.Rdev)), nil
}

// parseProcDevicesMajor scans /proc/devices content for driverName in the "Character devices:"
// section and returns its kernel major number.
func parseProcDevicesMajor(content, driverName string) (uint32, bool) {
	inCharSection := false
	scanner := bufio.NewScanner(strings.NewReader(content))
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if line == "" {
			continue
		}
		if strings.HasSuffix(line, ":") {
			inCharSection = line == "Character devices:"
			continue
		}
		if !inCharSection {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) != 2 || fields[1] != driverName {
			continue
		}
		major, err := strconv.ParseUint(fields[0], 10, 32)
		if err != nil {
			continue
		}
		return uint32(major), true
	}
	return 0, false
}

// discoverMainDevices returns all verified /dev/EtherCAT<N> character devices sorted by
// main-device index. When the ec_master kernel module is not loaded (no EtherCAT entry in
// procDevicesPath), it returns an empty slice and nil error so the plugin advertises zero capacity
// rather than failing.
func discoverMainDevices(devDir, procDevicesPath string, statFn statFunc) ([]mainDevice, error) {
	if statFn == nil {
		statFn = lstatCharDevice
	}

	procBytes, err := os.ReadFile(procDevicesPath)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil, nil
		}
		return nil, fmt.Errorf("read %s: %w", procDevicesPath, err)
	}

	expectedMajor, ok := parseProcDevicesMajor(string(procBytes), procEtherCATDriverName)
	if !ok {
		return nil, nil
	}

	entries, err := os.ReadDir(devDir)
	if err != nil {
		return nil, fmt.Errorf("read %s: %w", devDir, err)
	}

	var mainDevices []mainDevice
	for _, entry := range entries {
		match := etherCATNameRegexp.FindStringSubmatch(entry.Name())
		if len(match) < 2 {
			continue
		}
		index, err := strconv.Atoi(match[1])
		if err != nil {
			continue
		}

		// Build path strictly from the regex-validated basename to avoid path traversal.
		devPath := filepath.Join(devDir, match[0])
		isChar, major, err := statFn(devPath)
		if err != nil {
			if !errors.Is(err, os.ErrNotExist) {
				slog.Warn("Ignoring candidate device due to stat error", "path", devPath, "err", err)
			}
			continue
		}
		if !isChar {
			slog.Warn("Ignoring candidate device: not a direct character device (symlink or wrong file type)", "path", devPath)
			continue
		}
		if major != expectedMajor {
			slog.Warn("Ignoring candidate device due to major number mismatch", "path", devPath, "major", major, "driver", procEtherCATDriverName, "expected_major", expectedMajor)
			continue
		}

		mainDevices = append(mainDevices, mainDevice{
			index: index,
			path:  devPath,
		})
	}

	sort.Slice(mainDevices, func(i, j int) bool {
		return mainDevices[i].index < mainDevices[j].index
	})
	return mainDevices, nil
}
