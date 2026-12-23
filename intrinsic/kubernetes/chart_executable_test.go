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
	"net"
	"os"
	"path/filepath"
	"testing"
)

func TestResolveContainerdAddress(t *testing.T) {
	const uid = 1000
	xdgSocket := "/run/user/1000/custom-xdg/intrinsic-kind/containerd.sock"
	runUserSocket := "/run/user/1000/intrinsic-kind/containerd.sock"
	tmpSocket := "/tmp/intrinsic-kind-1000/containerd.sock"

	tests := []struct {
		name          string
		flagAddress   string
		envAddress    string
		xdgRuntimeDir string
		existing      map[string]bool
		want          string
	}{
		{
			name:          "flag_takes_precedence_over_env_and_existing",
			flagAddress:   "/custom/flag.sock",
			envAddress:    "/custom/env.sock",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				xdgSocket:                true,
				runUserSocket:            true,
				tmpSocket:                true,
			},
			want: "/custom/flag.sock",
		},
		{
			name:          "env_takes_precedence_over_existing",
			envAddress:    "/custom/env.sock",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				xdgSocket:                true,
			},
			want: "/custom/env.sock",
		},
		{
			name:          "default_k3s_socket_preferred_when_present",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				xdgSocket:                true,
				runUserSocket:            true,
				tmpSocket:                true,
			},
			want: defaultContainerdAddress,
		},
		{
			name:          "xdg_kind_socket_used_when_k3s_missing",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				xdgSocket:     true,
				runUserSocket: true,
				tmpSocket:     true,
			},
			want: xdgSocket,
		},
		{
			name:          "run_user_kind_socket_used_when_xdg_missing",
			xdgRuntimeDir: "",
			existing: map[string]bool{
				runUserSocket: true,
				tmpSocket:     true,
			},
			want: runUserSocket,
		},
		{
			name:          "tmp_kind_socket_used_when_run_user_missing",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				tmpSocket: true,
			},
			want: tmpSocket,
		},
		{
			name:          "fallback_to_default_k3s_address_when_no_socket_exists",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing:      map[string]bool{},
			want:          defaultContainerdAddress,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got := resolveContainerdAddress(
				tc.flagAddress,
				tc.envAddress,
				tc.xdgRuntimeDir,
				uid,
				func(path string) bool { return tc.existing[path] },
			)
			if got != tc.want {
				t.Errorf("resolveContainerdAddress() = %q, want %q", got, tc.want)
			}
		})
	}
}

func TestIsUnixSocket(t *testing.T) {
	tmpDir, err := os.MkdirTemp("", "socktest-")
	if err != nil {
		t.Fatalf("os.MkdirTemp() failed: %v", err)
	}
	t.Cleanup(func() { os.RemoveAll(tmpDir) })

	missingPath := filepath.Join(tmpDir, "missing.sock")
	if isUnixSocket(missingPath) {
		t.Errorf("isUnixSocket(%q) = true, want false for missing file", missingPath)
	}

	regularFile := filepath.Join(tmpDir, "regular")
	if err := os.WriteFile(regularFile, []byte("not a socket"), 0o600); err != nil {
		t.Fatalf("os.WriteFile() failed: %v", err)
	}
	if isUnixSocket(regularFile) {
		t.Errorf("isUnixSocket(%q) = true, want false for regular file", regularFile)
	}

	sockPath := filepath.Join(tmpDir, "containerd.sock")
	listener, err := net.Listen("unix", sockPath)
	if err != nil {
		t.Fatalf("net.Listen(unix, %q) failed: %v", sockPath, err)
	}
	t.Cleanup(func() { listener.Close() })

	if !isUnixSocket(sockPath) {
		t.Errorf("isUnixSocket(%q) = false, want true for unix socket", sockPath)
	}
}
