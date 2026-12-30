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

// Package kv provides inctl commands for inspecting the KVStore service.
package kv

import (
	"context"
	"errors"
	"fmt"
	"strings"
	"time"

	"intrinsic/assets/clientutils"
	"intrinsic/assets/cmdutils"
	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/util/cobrautil"

	"github.com/spf13/cobra"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	kvv1pb "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem_go_proto"
)

// defaultRPCTimeout bounds KVStore RPCs so unreachable workcells fail
// deterministically rather than hanging indefinitely.
const defaultRPCTimeout = 30 * time.Second

// dialCluster connects `kv` subcommands to the workcell selected by the
// command-line flags. It is a variable so tests can substitute an in-process
// gRPC server.
var dialCluster = func(ctx context.Context, flags *cmdutils.CmdFlags) (context.Context, *grpc.ClientConn, error) {
	ctx, conn, _, err := clientutils.DialClusterFromInctl(ctx, flags)
	if err != nil {
		if isDeadlineExceeded(err) {
			return nil, nil, formatDeadlineExceededError("failed to dial cluster", "", err)
		}
		return nil, nil, fmt.Errorf("failed to dial cluster: %w", err)
	}
	return ctx, conn, nil
}

func isUnimplemented(err error) bool {
	return status.Code(err) == codes.Unimplemented
}

func isDeadlineExceeded(err error) bool {
	return status.Code(err) == codes.DeadlineExceeded || errors.Is(err, context.DeadlineExceeded)
}

func formatDeadlineExceededError(action, extraHint string, err error) error {
	if extraHint != "" {
		return fmt.Errorf("%s: RPC timed out; retry with a larger --timeout (e.g. --timeout=2m) or %s: %w", action, extraHint, err)
	}
	return fmt.Errorf("%s: RPC timed out; retry with a larger --timeout (e.g. --timeout=2m): %w", action, err)
}

type kvFlags struct {
	cmdFlags     *cmdutils.CmdFlags
	namespace    string
	customPrefix string
	timeout      time.Duration
}

func isASCIIAlphaNum(c byte) bool {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
}

// validateCustomPrefix enforces the same strict allowlist as KVStore v1:
// `^[a-zA-Z0-9][a-zA-Z0-9_/-]*$` with no empty segments or trailing '/'.
func validateCustomPrefix(prefix string) error {
	if prefix == "" {
		return fmt.Errorf("--custom_prefix must not be empty")
	}
	if !isASCIIAlphaNum(prefix[0]) {
		return fmt.Errorf("--custom_prefix %q must start with an ASCII alphanumeric character", prefix)
	}
	if prefix[len(prefix)-1] == '/' {
		return fmt.Errorf("--custom_prefix %q must not end with '/'", prefix)
	}
	if strings.Contains(prefix, "//") {
		return fmt.Errorf("--custom_prefix %q must not contain empty segments ('//')", prefix)
	}
	for i := 0; i < len(prefix); i++ {
		c := prefix[i]
		if !isASCIIAlphaNum(c) && c != '_' && c != '/' && c != '-' {
			return fmt.Errorf("--custom_prefix %q contains disallowed character %q (allowed: A-Z, a-z, 0-9, '_', '-', '/')", prefix, string(c))
		}
	}
	return nil
}

func (f *kvFlags) validateTimeout() error {
	if f.timeout <= 0 {
		return fmt.Errorf("--timeout must be positive, got %s", f.timeout)
	}
	return nil
}

func (f *kvFlags) withRPCTimeout(ctx context.Context) (context.Context, context.CancelFunc) {
	return context.WithTimeout(ctx, f.timeout)
}

func (f *kvFlags) namespaceLabel() string {
	if f.customPrefix != "" {
		return "custom_" + f.customPrefix
	}
	if f.namespace == "" {
		return "local"
	}
	return f.namespace
}

func (f *kvFlags) namespaceFlagHint() string {
	if f.customPrefix != "" {
		return " --custom_prefix=" + f.customPrefix
	}
	if f.namespace != "" && f.namespace != "local" {
		return " --namespace=" + f.namespace
	}
	return ""
}

// resolveNamespace converts --namespace / --custom_prefix into a v1 Namespace
// proto and reports whether the target is the default local namespace (the only
// namespace supported by the legacy KVStore service).
func (f *kvFlags) resolveNamespace() (*kvv1pb.Namespace, bool, error) {
	if f.namespace != "" && f.customPrefix != "" {
		return nil, false, fmt.Errorf("--namespace and --custom_prefix are mutually exclusive")
	}
	if f.customPrefix != "" {
		if err := validateCustomPrefix(f.customPrefix); err != nil {
			return nil, false, err
		}
		return &kvv1pb.Namespace{
			Namespace: &kvv1pb.Namespace_CustomPrefix{
				CustomPrefix: f.customPrefix,
			},
		}, false, nil
	}

	var known kvv1pb.KnownNamespace
	var isDefaultLocal bool
	switch f.namespace {
	case "", "local":
		known = kvv1pb.KnownNamespace_KNOWN_NAMESPACE_DEFAULT
		isDefaultLocal = true
	case "workcell_replicated":
		known = kvv1pb.KnownNamespace_KNOWN_NAMESPACE_WORKCELL_REPLICATED
	case "global_replicated":
		known = kvv1pb.KnownNamespace_KNOWN_NAMESPACE_GLOBAL_REPLICATED
	case "interipc":
		known = kvv1pb.KnownNamespace_KNOWN_NAMESPACE_INTERIPC_KV
	default:
		return nil, false, fmt.Errorf("invalid --namespace %q: must be one of local, workcell_replicated, global_replicated, interipc", f.namespace)
	}

	return &kvv1pb.Namespace{
		Namespace: &kvv1pb.Namespace_KnownNamespace{
			KnownNamespace: known,
		},
	}, isDefaultLocal, nil
}

// NewCommand constructs a fresh `kv` command tree (`list`, `get`).
func NewCommand() *cobra.Command {
	cmd := cobrautil.ParentOfNestedSubcommands("kv", "Inspect the KV store on a workcell.")
	cmd.Long = `Inspect keys and values stored in the Zenoh-backed KV store on a workcell.

Connect to a local workcell with --address, or to a cloud workcell with --org
and either --cluster or --solution.`
	cmd.Example = `  # List keys on a local workcell:
  inctl kv list --address=localhost:17080

  # Inspect key metadata without downloading the payload:
  inctl kv get sensors/cam0 --max_payload_size_bytes=0 --org=<org> --cluster=<cluster> -o json`

	flags := cmdutils.NewCmdFlags()
	flags.SetCommand(cmd)
	flags.AddFlagsAddressClusterSolution()
	flags.AddFlagsProjectOrgOptional()

	kf := &kvFlags{cmdFlags: flags}
	cmd.PersistentFlags().StringVar(
		&kf.namespace,
		"namespace",
		"",
		"Well-known KV store namespace (local, workcell_replicated, global_replicated, interipc). Defaults to local.",
	)
	cmd.PersistentFlags().StringVar(
		&kf.customPrefix,
		"custom_prefix",
		"",
		"Custom Zenoh key prefix for the KV store (mutually exclusive with --namespace).",
	)
	cmd.PersistentFlags().DurationVar(
		&kf.timeout,
		"timeout",
		defaultRPCTimeout,
		"Maximum duration to wait for KV store RPCs (e.g. 30s, 2m).",
	)
	cmd.MarkFlagsMutuallyExclusive("namespace", "custom_prefix")
	_ = cmd.RegisterFlagCompletionFunc("namespace", func(_ *cobra.Command, _ []string, _ string) ([]string, cobra.ShellCompDirective) {
		return []string{"local", "workcell_replicated", "global_replicated", "interipc"}, cobra.ShellCompDirectiveNoFileComp
	})

	cmd.AddCommand(
		newListCmd(kf),
		newGetCmd(kf),
	)
	return cmd
}

// KVCmd is the `inctl kv` parent command registered on RootCmd.
var KVCmd = NewCommand()

func init() {
	root.RootCmd.AddCommand(KVCmd)
}
