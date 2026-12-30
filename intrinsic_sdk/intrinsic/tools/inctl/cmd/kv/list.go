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

package kv

import (
	"context"
	"fmt"
	"slices"
	"strings"

	"intrinsic/tools/inctl/util/printer"

	"github.com/spf13/cobra"
	"google.golang.org/grpc"

	kvpb "intrinsic/platform/pubsub/kvstore_grpc/kvstore_go_proto"
	kvv1pb "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem_go_proto"
)

const legacyKVStorePrefix = "kv_store/"

type listJSONOutput struct {
	Keys []string `json:"keys"`
}

type listKeyEntry struct {
	Key string `json:"key"`
}

// listKeys fetches all matching keys from the KV store.
// All matching entries are returned because Zenoh does not support pagination.
func listKeys(ctx context.Context, conn *grpc.ClientConn, ns *kvv1pb.Namespace, keyExpr string, allowLegacyFallback bool) ([]string, error) {
	v1Client := kvv1pb.NewKVStoreClient(conn)
	v1Resp, err := v1Client.List(ctx, &kvv1pb.ListRequest{
		Namespace: ns,
		KeyExpr:   keyExpr,
	})
	if err == nil {
		return v1Resp.GetKeys(), nil
	}
	if !isUnimplemented(err) {
		if isDeadlineExceeded(err) {
			return nil, formatDeadlineExceededError("failed to list keys", "narrow results with --key_expr", err)
		}
		return nil, fmt.Errorf("failed to list keys: %w", err)
	}
	if !allowLegacyFallback {
		return nil, fmt.Errorf("KVStore v1 service is not available on this workcell; non-local --namespace and --custom_prefix require KVStore v1 (omit --namespace or use --namespace=local for the legacy store): %w", err)
	}
	if keyExpr != "" {
		return nil, fmt.Errorf("KVStore v1 service is not available on this workcell; --key_expr requires KVStore v1; rerun without --key_expr: %w", err)
	}

	legacyClient := kvpb.NewKVStoreClient(conn)
	legacyResp, err := legacyClient.List(ctx, &kvpb.ListRequest{})
	if err != nil {
		if isDeadlineExceeded(err) {
			return nil, formatDeadlineExceededError("failed to list keys (legacy KVStore fallback)", "", err)
		}
		return nil, fmt.Errorf("failed to list keys (legacy KVStore fallback): %w", err)
	}
	rawKeys := legacyResp.GetKeys()
	keys := make([]string, len(rawKeys))
	for i, k := range rawKeys {
		// Legacy KVStore.List returns keys prefixed with "kv_store/", whereas
		// both v1 and legacy Get expect keys relative to the namespace.
		keys[i] = strings.TrimPrefix(k, legacyKVStorePrefix)
	}
	return keys, nil
}

func writeListOutput(prtr printer.CommandPrinter, outputType printer.OutputType, keys []string) {
	switch outputType {
	case printer.OutputTypeJSON:
		if keys == nil {
			keys = []string{}
		}
		prtr.Println(listJSONOutput{Keys: keys})
	case printer.OutputTypeNDJSON:
		for _, key := range keys {
			prtr.Println(listKeyEntry{Key: key})
		}
	default:
		for _, key := range keys {
			prtr.Println(key)
		}
	}
}

func runList(cmd *cobra.Command, kf *kvFlags, keyExpr string) error {
	if err := kf.validateTimeout(); err != nil {
		return err
	}
	ns, allowLegacyFallback, err := kf.resolveNamespace()
	if err != nil {
		return err
	}

	prtr, err := printer.NewPrinterFromCommand(cmd)
	if err != nil {
		return err
	}

	rpcCtx, cancel := kf.withRPCTimeout(cmd.Context())
	defer cancel()

	ctx, conn, err := dialCluster(rpcCtx, kf.cmdFlags)
	if err != nil {
		return err
	}
	defer conn.Close()

	keys, err := listKeys(ctx, conn, ns, keyExpr, allowLegacyFallback)
	if err != nil {
		return err
	}

	slices.Sort(keys)
	writeListOutput(prtr, printer.GetFlagOutputType(cmd), keys)
	return nil
}

func newListCmd(kf *kvFlags) *cobra.Command {
	var keyExpr string

	cmd := &cobra.Command{
		Use:   "list",
		Short: "List keys in the KV store.",
		Long: `List keys in the KV store on a workcell.

All matching entries are returned because Zenoh does not support pagination.
Use --key_expr to narrow results with Zenoh wildcards (*, **, $*).
Supports global -o/--output formats: text (default), json, and ndjson.`,
		Example: `  # List all keys in the default local namespace on a local workcell:
  inctl kv list --address=localhost:17080

  # Filter keys with a Zenoh key expression and emit JSON:
  inctl kv list --org=<org> --cluster=<cluster> --key_expr="sensors/*" -o json

  # List keys in the global replicated namespace on a running solution:
  inctl kv list --org=<org> --solution=<solution> --namespace=global_replicated`,
		Args: cobra.NoArgs,
		RunE: func(cmd *cobra.Command, args []string) error {
			return runList(cmd, kf, keyExpr)
		},
	}

	cmd.Flags().StringVar(
		&keyExpr,
		"key_expr",
		"",
		"Zenoh key expression relative to the namespace to filter keys (supports *, **, and $* wildcards). If omitted or empty, all keys are returned.",
	)

	return cmd
}
