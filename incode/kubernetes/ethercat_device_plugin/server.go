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
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/fsnotify/fsnotify"
	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
	pluginapi "k8s.io/kubelet/pkg/apis/deviceplugin/v1beta1"
)

const (
	// defaultDebounceDelay coalesces bursty /dev events during kernel driver initialization
	// (e.g. when EtherCAT0, EtherCAT1, ... nodes are created in quick succession).
	defaultDebounceDelay = 500 * time.Millisecond
	// defaultRescanInterval periodically reconciles /dev in case an fsnotify event is missed.
	defaultRescanInterval = 30 * time.Second
	socketDialTimeout     = 5 * time.Second
)

// pluginConfig configures host paths, plugin socket directory, and scan timings.
type pluginConfig struct {
	devDir          string
	procDevicesPath string
	pluginDir       string
	debounceDelay   time.Duration
	rescanInterval  time.Duration
	statFn          statFunc
}

func (c pluginConfig) withDefaults() pluginConfig {
	if c.devDir == "" {
		c.devDir = defaultDevDir
	}
	if c.procDevicesPath == "" {
		c.procDevicesPath = defaultProcDevicesPath
	}
	if c.pluginDir == "" {
		c.pluginDir = pluginapi.DevicePluginPath
	}
	if c.debounceDelay <= 0 {
		c.debounceDelay = defaultDebounceDelay
	}
	if c.rescanInterval <= 0 {
		c.rescanInterval = defaultRescanInterval
	}
	if c.statFn == nil {
		c.statFn = lstatCharDevice
	}
	return c
}

// deviceSnapshot holds an immutable view of advertised Kubelet devices and ContainerAllocateResponse
// device specs produced by a backend discovery pass.
type deviceSnapshot struct {
	slots     []*pluginapi.Device
	specs     []*pluginapi.DeviceSpec
	signature string
}

// pluginSpec parameterizes one Kubernetes extended-resource device plugin instance.
type pluginSpec struct {
	name         string
	resourceName string
	socketName   string
	matchDevFile func(base string) bool
	discoverFn   func(cfg pluginConfig) (deviceSnapshot, error)
}

var registeredPluginFactories = []func() pluginSpec{
	newEtherlabPluginSpec,
}

func registerPluginFactory(factory func() pluginSpec) {
	registeredPluginFactories = append(registeredPluginFactories, factory)
}

func defaultPluginSpecs() []pluginSpec {
	specs := make([]pluginSpec, 0, len(registeredPluginFactories))
	for _, factory := range registeredPluginFactories {
		specs = append(specs, factory())
	}
	return specs
}

// devicePluginServer exposes host EtherCAT character devices to Kubelet via the v1beta1 Device
// Plugin API for a single pluginSpec.
//
// Design & operational notes (EtherLab backend):
//  1. Opaque slot capacity tokens: ListAndWatch advertises one opaque slot ("slot-0", "slot-1", ...)
//     per discovered /dev/EtherCAT* node. Slot IDs carry NO physical main-device index meaning;
//     "slot-1" does not correspond to /dev/EtherCAT1.
//  2. Cached pod allocation: Kubelet checkpoints Allocate() results once at pod admission and
//     reuses them across container restarts without calling Allocate() again. Because Allocate()
//     injects every currently discovered /dev/EtherCAT* DeviceSpec into the HWM container:
//     - Removing a main-device after pod admission causes CreateContainerError on restart of
//     existing HWM pods until the pod is deleted and recreated (kubectl delete pod).
//     - Late hotplug of a missing main-device while an HWM pod is in CrashLoopBackOff also
//     requires pod deletion/recreation (StatefulSets do not recreate crash-looping pods).
//     - Shrinking main-device count (e.g. 2 -> 1) removes slot-1 from ListAndWatch; if an existing
//     Pod 0 holds slot-1, slot-0 may briefly look schedulable to Kubelet until Pod 0 is
//     recreated. IgH ecrt_request_master(N) returns -EBUSY to prevent two apps claiming the
//     same main-device index.
type devicePluginServer struct {
	pluginapi.UnimplementedDevicePluginServer

	spec pluginSpec
	cfg  pluginConfig

	mu         sync.RWMutex
	snapshot   deviceSnapshot
	watchChans map[chan []*pluginapi.Device]struct{}
	grpcServer *grpc.Server
}

// newDevicePluginServer returns a configured plugin instance after performing an initial scan.
func newDevicePluginServer(spec pluginSpec, cfg pluginConfig) (*devicePluginServer, error) {
	cfg = cfg.withDefaults()
	snap, err := spec.discoverFn(cfg)
	if err != nil {
		return nil, err
	}
	return &devicePluginServer{
		spec:       spec,
		cfg:        cfg,
		snapshot:   snap,
		watchChans: make(map[chan []*pluginapi.Device]struct{}),
	}, nil
}

// socketPath returns the full path to the plugin's UNIX domain socket.
func (p *devicePluginServer) socketPath() string {
	return filepath.Join(p.cfg.pluginDir, p.spec.socketName)
}

func dialUnix(unixSocketPath string) (*grpc.ClientConn, error) {
	conn, err := grpc.NewClient(
		"unix://"+unixSocketPath,
		grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithNoProxy(),
	)
	if err != nil {
		return nil, fmt.Errorf("create gRPC client for %s: %w", unixSocketPath, err)
	}
	return conn, nil
}

func waitForServer(socket string, timeout time.Duration) error {
	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()
	conn, err := (&net.Dialer{}).DialContext(ctx, "unix", socket)
	if err != nil {
		return fmt.Errorf("failed dialing %s: %w", socket, err)
	}
	_ = conn.Close()
	return nil
}

// start launches the device plugin gRPC server on its UNIX domain socket.
// Note: start succeeds immediately even when zero devices exist so Kubelet learns explicit zero
// capacity rather than timing out waiting for hardware.
func (p *devicePluginServer) start() error {
	unixSockPath := p.socketPath()
	if err := waitForServer(unixSockPath, 200*time.Millisecond); err == nil {
		return fmt.Errorf("socket %s is already in use", unixSockPath)
	}
	if err := os.Remove(unixSockPath); err != nil && !errors.Is(err, os.ErrNotExist) {
		return fmt.Errorf("failed to remove stale socket %s: %w", unixSockPath, err)
	}
	sock, err := net.Listen("unix", unixSockPath)
	if err != nil {
		return fmt.Errorf("failed to listen on %s: %w", unixSockPath, err)
	}

	srv := grpc.NewServer()
	pluginapi.RegisterDevicePluginServer(srv, p)

	p.mu.Lock()
	p.grpcServer = srv
	p.mu.Unlock()

	go func() {
		if err := srv.Serve(sock); err != nil {
			slog.Error("Device plugin gRPC server stopped", "plugin", p.spec.name, "socket", unixSockPath, "err", err)
		}
	}()

	if err := waitForServer(unixSockPath, socketDialTimeout); err != nil {
		p.stop()
		return fmt.Errorf("failed to establish initial server connection: %w", err)
	}
	return nil
}

// stop stops the gRPC server and closes active ListAndWatch subscriber channels.
func (p *devicePluginServer) stop() {
	if p == nil {
		return
	}
	p.mu.Lock()
	srv := p.grpcServer
	p.grpcServer = nil
	for ch := range p.watchChans {
		close(ch)
		delete(p.watchChans, ch)
	}
	p.mu.Unlock()

	if srv != nil {
		srv.Stop()
	}
}

// registerToKubelet registers the plugin endpoint and resource name with Kubelet.
func (p *devicePluginServer) registerToKubelet(ctx context.Context) error {
	kubeletSocket := filepath.Join(p.cfg.pluginDir, filepath.Base(pluginapi.KubeletSocket))
	regCtx, cancel := context.WithTimeout(ctx, socketDialTimeout)
	defer cancel()

	conn, err := dialUnix(kubeletSocket)
	if err != nil {
		return fmt.Errorf("failed to connect to %s: %w", kubeletSocket, err)
	}
	defer conn.Close()

	client := pluginapi.NewRegistrationClient(conn)
	request := &pluginapi.RegisterRequest{
		Version:      pluginapi.Version,
		Endpoint:     p.spec.socketName,
		ResourceName: p.spec.resourceName,
	}
	if _, err := client.Register(regCtx, request); err != nil {
		return fmt.Errorf("failed to register %s with kubelet: %w", p.spec.resourceName, err)
	}
	slog.InfoContext(ctx, "Registered device plugin with kubelet", "plugin", p.spec.name, "resource", p.spec.resourceName, "endpoint", p.spec.socketName, "device_count", len(p.snapshotDevices().slots))
	return nil
}

// watchDevices watches devDir for matching device hotplug events (debounced by debounceDelay) and
// runs a fallback periodic scan until ctx is canceled.
func (p *devicePluginServer) watchDevices(ctx context.Context) error {
	watcher, err := fsnotify.NewWatcher()
	if err != nil {
		return fmt.Errorf("create dev fsnotify watcher: %w", err)
	}
	defer watcher.Close()

	if err := watcher.Add(p.cfg.devDir); err != nil {
		return fmt.Errorf("watch %s: %w", p.cfg.devDir, err)
	}
	// Re-scan once after adding the watch so devices created right after startup are not delayed
	// until the first periodic rescan tick.
	if _, err := p.refresh(); err != nil {
		slog.Error("Initial device discovery refresh failed", "plugin", p.spec.name, "err", err)
	}

	rescanTicker := time.NewTicker(p.cfg.rescanInterval)
	defer rescanTicker.Stop()

	// Initialize stopped debounce timer to coalesce bursts during kernel module initialization.
	debounceTimer := time.NewTimer(p.cfg.debounceDelay)
	if !debounceTimer.Stop() {
		select {
		case <-debounceTimer.C:
		default:
		}
	}
	defer debounceTimer.Stop()

	for {
		select {
		case <-ctx.Done():
			return nil
		case event, ok := <-watcher.Events:
			if !ok {
				if ctx.Err() != nil {
					return nil
				}
				return fmt.Errorf("dev fsnotify events channel closed unexpectedly on %s", p.cfg.devDir)
			}
			if p.spec.matchDevFile(filepath.Base(event.Name)) {
				if !debounceTimer.Stop() {
					select {
					case <-debounceTimer.C:
					default:
					}
				}
				debounceTimer.Reset(p.cfg.debounceDelay)
			}
		case <-debounceTimer.C:
			if _, err := p.refresh(); err != nil {
				slog.Error("Device discovery refresh failed", "plugin", p.spec.name, "err", err)
			}
		case <-rescanTicker.C:
			if _, err := p.refresh(); err != nil {
				slog.Error("Periodic device discovery refresh failed", "plugin", p.spec.name, "err", err)
			}
		case err, ok := <-watcher.Errors:
			if !ok {
				if ctx.Err() != nil {
					return nil
				}
				return fmt.Errorf("dev fsnotify errors channel closed unexpectedly on %s", p.cfg.devDir)
			}
			slog.Warn("Device watcher error", "plugin", p.spec.name, "dir", p.cfg.devDir, "err", err)
		}
	}
}

// refresh re-scans host devices and notifies all ListAndWatch streams if the set changed.
func (p *devicePluginServer) refresh() (bool, error) {
	next, err := p.spec.discoverFn(p.cfg)
	if err != nil {
		return false, err
	}

	p.mu.Lock()
	changed := p.snapshot.signature != next.signature || len(p.snapshot.slots) != len(next.slots)
	if changed {
		p.snapshot = next
		// Share one read-only slot slice across subscribers while holding p.mu so stop() and
		// ListAndWatch cleanup cannot close any channel concurrently.
		slots := cloneDevices(next.slots)
		for ch := range p.watchChans {
			// Replace stale pending update so slow consumers always get the latest snapshot.
			select {
			case <-ch:
			default:
			}
			select {
			case ch <- slots:
			default:
			}
		}
	}
	p.mu.Unlock()

	if changed {
		slog.Info("EtherCAT devices updated", "plugin", p.spec.name, "resource", p.spec.resourceName, "slots", len(next.slots), "signature", next.signature)
	}
	return changed, nil
}

func (p *devicePluginServer) snapshotDevices() deviceSnapshot {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return p.snapshot
}

func cloneDevices(src []*pluginapi.Device) []*pluginapi.Device {
	out := make([]*pluginapi.Device, len(src))
	for i, d := range src {
		copyDev := *d
		out[i] = &copyDev
	}
	return out
}

func cloneDeviceSpecs(src []*pluginapi.DeviceSpec) []*pluginapi.DeviceSpec {
	out := make([]*pluginapi.DeviceSpec, len(src))
	for i, s := range src {
		copySpec := *s
		out[i] = &copySpec
	}
	return out
}

// ListAndWatch sends the current slot list and streams updates whenever discovered devices change.
func (p *devicePluginServer) ListAndWatch(_ *pluginapi.Empty, stream pluginapi.DevicePlugin_ListAndWatchServer) error {
	ch := make(chan []*pluginapi.Device, 1)

	p.mu.Lock()
	initial := cloneDevices(p.snapshot.slots)
	p.watchChans[ch] = struct{}{}
	p.mu.Unlock()

	defer func() {
		p.mu.Lock()
		if _, exists := p.watchChans[ch]; exists {
			delete(p.watchChans, ch)
			close(ch)
		}
		p.mu.Unlock()
	}()

	if err := stream.Send(&pluginapi.ListAndWatchResponse{Devices: initial}); err != nil {
		return err
	}

	for {
		select {
		case <-stream.Context().Done():
			return nil
		case next, ok := <-ch:
			if !ok {
				return nil
			}
			if err := stream.Send(&pluginapi.ListAndWatchResponse{Devices: cloneDevices(next)}); err != nil {
				return err
			}
		}
	}
}

// requestedDeviceIDs flattens requested device IDs across all containers for structured logging.
func requestedDeviceIDs(req *pluginapi.AllocateRequest) []string {
	var ids []string
	for _, cr := range req.GetContainerRequests() {
		ids = append(ids, cr.GetDevicesIds()...)
	}
	return ids
}

// Allocate returns one ContainerAllocateResponse per ContainerAllocateRequest, injecting all
// currently discovered device nodes owned by this plugin into each container.
//
// Security & correctness invariants:
//   - DeviceSpec paths come solely from server-validated discoverFn snapshots, never from
//     req.ContainerRequests[i].DevicesIds strings.
//   - Response length strictly matches len(req.ContainerRequests) as required by Kubelet v1beta1.
func (p *devicePluginServer) Allocate(ctx context.Context, req *pluginapi.AllocateRequest) (*pluginapi.AllocateResponse, error) {
	// Log scalar attributes rather than the proto message so slog.TextHandler does not quote and escape ".
	slog.InfoContext(ctx, "Allocate request",
		"plugin", p.spec.name,
		"container_count", len(req.GetContainerRequests()),
		"devices_ids", strings.Join(requestedDeviceIDs(req), ","),
	)

	snap := p.snapshotDevices()
	resp := &pluginapi.AllocateResponse{
		ContainerResponses: make([]*pluginapi.ContainerAllocateResponse, 0, len(req.GetContainerRequests())),
	}

	for range req.GetContainerRequests() {
		resp.ContainerResponses = append(resp.ContainerResponses, &pluginapi.ContainerAllocateResponse{
			Devices: cloneDeviceSpecs(snap.specs),
		})
	}
	return resp, nil
}

// GetDevicePluginOptions reports optional Kubelet capabilities (none needed here).
func (p *devicePluginServer) GetDevicePluginOptions(context.Context, *pluginapi.Empty) (*pluginapi.DevicePluginOptions, error) {
	return &pluginapi.DevicePluginOptions{
		PreStartRequired:                false,
		GetPreferredAllocationAvailable: false,
	}, nil
}

// PreStartContainer is unused because PreStartRequired is false.
func (p *devicePluginServer) PreStartContainer(context.Context, *pluginapi.PreStartContainerRequest) (*pluginapi.PreStartContainerResponse, error) {
	return &pluginapi.PreStartContainerResponse{}, nil
}

// GetPreferredAllocation is unused because GetPreferredAllocationAvailable is false.
func (p *devicePluginServer) GetPreferredAllocation(context.Context, *pluginapi.PreferredAllocationRequest) (*pluginapi.PreferredAllocationResponse, error) {
	return &pluginapi.PreferredAllocationResponse{}, nil
}
