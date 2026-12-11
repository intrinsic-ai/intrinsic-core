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

// ethercat-device-plugin exposes host EtherCAT kernel driver device nodes to Kubernetes pods via
// the Kubelet Device Plugin v1beta1 API without requiring privileged pods or fixed hostPath mounts.
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"

	intrinsic "intrinsic/production/intrinsic"

	"github.com/fsnotify/fsnotify"
	pluginapi "k8s.io/kubelet/pkg/apis/deviceplugin/v1beta1"
)

const defaultRetryDelay = 5 * time.Second

func newFSWatcher(paths ...string) (*fsnotify.Watcher, error) {
	watcher, err := fsnotify.NewWatcher()
	if err != nil {
		return nil, err
	}
	for _, p := range paths {
		if err := watcher.Add(p); err != nil {
			_ = watcher.Close()
			return nil, err
		}
	}
	return watcher, nil
}

func startAndRegister(ctx context.Context, plugin *devicePluginServer, retryDelay time.Duration) error {
	plugin.stop()

	for {
		if err := plugin.start(); err != nil {
			slog.Error("Failed to start plugin server", "plugin", plugin.spec.name, "err", err)
		} else if err := plugin.registerToKubelet(ctx); err != nil {
			slog.Error("Failed to register plugin with kubelet", "plugin", plugin.spec.name, "err", err)
			plugin.stop()
		} else {
			return nil
		}

		timer := time.NewTimer(retryDelay)
		select {
		case <-ctx.Done():
			timer.Stop()
			return ctx.Err()
		case <-timer.C:
		}
	}
}

func run(ctx context.Context, cfg pluginConfig, specs []pluginSpec, retryDelay time.Duration) error {
	if retryDelay <= 0 {
		retryDelay = defaultRetryDelay
	}
	if len(specs) == 0 {
		return fmt.Errorf("no device plugin specs configured")
	}

	plugins := make([]*devicePluginServer, 0, len(specs))
	for _, spec := range specs {
		p, err := newDevicePluginServer(spec, cfg)
		if err != nil {
			return fmt.Errorf("initialize %s device plugin: %w", spec.name, err)
		}
		defer p.stop()
		plugins = append(plugins, p)
	}

	watchErrCh := make(chan error, len(plugins))
	for _, p := range plugins {
		go func(srv *devicePluginServer) {
			if err := srv.watchDevices(ctx); err != nil {
				watchErrCh <- fmt.Errorf("%s device watcher exited unexpectedly: %w", srv.spec.name, err)
			}
		}(p)
	}

	// Watch the parent device-plugins directory rather than individual socket files directly:
	// Linux inotify withholds IN_DELETE_SELF on a file watch until the listening AF_UNIX fd closes,
	// whereas the parent directory receives IN_DELETE (fsnotify.Remove) immediately on unlink().
	pluginDir := plugins[0].cfg.pluginDir
	dirWatcher, err := newFSWatcher(pluginDir)
	if err != nil {
		return fmt.Errorf("watch %s: %w", pluginDir, err)
	}
	defer dirWatcher.Close()

	for _, p := range plugins {
		if err := startAndRegister(ctx, p, retryDelay); err != nil {
			// Context canceled via signal while retrying startup.
			return nil
		}
	}

	kubeletSocketName := filepath.Base(pluginapi.KubeletSocket)

	for {
		select {
		case <-ctx.Done():
			slog.Info("Received shutdown signal, stopping.")
			return nil
		case err := <-watchErrCh:
			return err
		case event, ok := <-dirWatcher.Events:
			if !ok {
				return fmt.Errorf("inotify watcher closed on %s", pluginDir)
			}
			base := filepath.Base(event.Name)
			if base == kubeletSocketName && event.Has(fsnotify.Create) {
				slog.Info("Kubelet socket recreated, restarting and re-registering plugins", "path", event.Name)
				for _, p := range plugins {
					if err := startAndRegister(ctx, p, retryDelay); err != nil {
						return nil
					}
				}
				continue
			}
			if !event.Has(fsnotify.Remove) && !event.Has(fsnotify.Rename) {
				continue
			}
			for _, p := range plugins {
				if base != filepath.Base(p.socketPath()) {
					continue
				}
				// p.stop()/start() also unlink the socket and queue self-Remove events while
				// startAndRegister runs synchronously on this goroutine. Checking os.Lstat after
				// startAndRegister ensures those stale self-unlinks do not loop endlessly.
				if _, err := os.Lstat(p.socketPath()); errors.Is(err, os.ErrNotExist) {
					slog.Info("Plugin socket removed or renamed, restarting plugin", "plugin", p.spec.name, "path", p.socketPath())
					if err := startAndRegister(ctx, p, retryDelay); err != nil {
						return nil
					}
				}
			}
		case err, ok := <-dirWatcher.Errors:
			if !ok {
				return fmt.Errorf("inotify error channel closed on %s", pluginDir)
			}
			slog.Warn("inotify watcher error", "dir", pluginDir, "err", err)
		}
	}
}

func main() {
	slog.SetDefault(slog.New(slog.NewTextHandler(os.Stderr, nil)))
	intrinsic.Init()

	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM, syscall.SIGQUIT)
	defer stop()

	if err := run(ctx, pluginConfig{}, defaultPluginSpecs(), defaultRetryDelay); err != nil {
		slog.Error("EtherCAT device plugin exited with error", "err", err)
		os.Exit(1)
	}
}
