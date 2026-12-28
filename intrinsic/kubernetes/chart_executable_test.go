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

func TestKindClusterNameFromContext(t *testing.T) {
	tests := []struct {
		kubeContext string
		want        string
	}{
		{kubeContext: "kind-intrinsic", want: "intrinsic"},
		{kubeContext: "kind-wt-1", want: "wt-1"},
		{kubeContext: "kind-a", want: "a"},
		{kubeContext: "", want: ""},
		{kubeContext: "k3s", want: ""},
		{kubeContext: "kind-", want: ""},
		{kubeContext: "kind--bad", want: ""},
		{kubeContext: "kind-bad-", want: ""},
		{kubeContext: "kind-../evil", want: ""},
		{kubeContext: "kind-Upper", want: ""},
	}
	for _, tc := range tests {
		if got := kindClusterNameFromContext(tc.kubeContext); got != tc.want {
			t.Errorf("kindClusterNameFromContext(%q) = %q, want %q", tc.kubeContext, got, tc.want)
		}
	}
}

func TestResolveContainerdAddress(t *testing.T) {
	const uid = 1000
	xdgSocket := "/run/user/1000/custom-xdg/intrinsic-kind/containerd.sock"
	runUserSocket := "/run/user/1000/intrinsic-kind/containerd.sock"
	tmpSocket := "/tmp/intrinsic-kind-1000/containerd.sock"
	clusterXdgSocket := "/run/user/1000/custom-xdg/intrinsic-kind/worktree-a.sock"
	clusterRunUserSocket := "/run/user/1000/intrinsic-kind/worktree-a.sock"
	clusterTmpSocket := "/tmp/intrinsic-kind-1000/worktree-a.sock"

	tests := []struct {
		name          string
		flagAddress   string
		envAddress    string
		kubeContext   string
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
		{
			name:          "kind_context_prefers_cluster_socket_over_k3s_and_default",
			kubeContext:   "kind-worktree-a",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				xdgSocket:                true,
				clusterXdgSocket:         true,
				clusterRunUserSocket:     true,
				clusterTmpSocket:         true,
			},
			want: clusterXdgSocket,
		},
		{
			name:          "kind_context_run_user_and_tmp_fallbacks_for_cluster_socket",
			kubeContext:   "kind-worktree-a",
			xdgRuntimeDir: "",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				runUserSocket:            true,
				clusterTmpSocket:         true,
			},
			want: clusterTmpSocket,
		},
		{
			name:          "kind_context_run_user_socket_preferred_when_xdg_unset",
			kubeContext:   "kind-worktree-a",
			xdgRuntimeDir: "",
			existing: map[string]bool{
				defaultContainerdAddress: true,
				clusterRunUserSocket:     true,
				clusterTmpSocket:         true,
			},
			want: clusterRunUserSocket,
		},
		{
			name:          "kind_context_falls_back_to_k3s_or_default_when_cluster_socket_missing",
			kubeContext:   "kind-worktree-a",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				xdgSocket: true,
			},
			want: xdgSocket,
		},
		{
			name:          "non_kind_context_ignores_cluster_socket",
			kubeContext:   "k3s",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				clusterXdgSocket: true,
				xdgSocket:        true,
			},
			want: xdgSocket,
		},
		{
			name:          "invalid_kind_context_does_not_traverse_paths",
			kubeContext:   "kind-../evil",
			xdgRuntimeDir: "/run/user/1000/custom-xdg",
			existing: map[string]bool{
				"/run/user/1000/custom-xdg/intrinsic-kind/../evil.sock": true,
				xdgSocket: true,
			},
			want: xdgSocket,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got := resolveContainerdAddress(
				tc.flagAddress,
				tc.envAddress,
				tc.kubeContext,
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

	symlinkPath := filepath.Join(tmpDir, "symlink.sock")
	if err := os.Symlink("containerd.sock", symlinkPath); err != nil {
		t.Fatalf("os.Symlink() failed: %v", err)
	}
	if !isUnixSocket(symlinkPath) {
		t.Errorf("isUnixSocket(%q) = false, want true for symlink to unix socket", symlinkPath)
	}
}
