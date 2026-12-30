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
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"

	"intrinsic/tools/inctl/util/printer"

	"github.com/spf13/cobra"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoregistry"
	"google.golang.org/protobuf/types/known/anypb"
	"gopkg.in/yaml.v3"

	kvpb "intrinsic/platform/pubsub/kvstore_grpc/kvstore_go_proto"
	kvv1pb "intrinsic/platform/pubsub/kvstore_grpc/v1/kvstore_grpc_onprem_go_proto"
)

const (
	// defaultMaxPayloadSizeBytes caps per-key downloads so large blobs require
	// an explicit opt-in via --max_payload_size_bytes.
	defaultMaxPayloadSizeBytes int64 = 10_000
	// maxConcurrentGetRPCs bounds parallel Get RPCs for variadic batch requests
	// to avoid overwhelming the workcell KVStore gRPC server.
	maxConcurrentGetRPCs  = 8
	maxNamespaceSlugLen   = 40
	maxKeySlugLen         = 120
	outputFormatBinary    = "binary"
	outputFormatTextproto = "textproto"
)

type getResult struct {
	typeURL        string
	size           int64
	anyValue       *anypb.Any
	data           []byte
	payloadOmitted bool
}

type getOutput struct {
	Key              string  `yaml:"key" json:"key"`
	Type             string  `yaml:"type,omitempty" json:"type,omitempty"`
	Size             *int64  `yaml:"size,omitempty" json:"size,omitempty"`
	OutputPath       string  `yaml:"output_path,omitempty" json:"output_path,omitempty"`
	OutputFileFormat string  `yaml:"output_file_format,omitempty" json:"output_file_format,omitempty"`
	ValueProto       *string `yaml:"value_proto,omitempty" json:"value_proto,omitempty"`
	ValueRaw         *string `yaml:"value_raw,omitempty" json:"value_raw,omitempty"`
	PayloadOmitted   bool    `yaml:"payload_omitted,omitempty" json:"payload_omitted,omitempty"`
	Error            string  `yaml:"error,omitempty" json:"error,omitempty"`
}

type getJSONOutput struct {
	Entries []getOutput `json:"entries"`
}

type getYAMLOutput []getOutput

func (o getYAMLOutput) String() string {
	yamlBytes, err := yaml.Marshal([]getOutput(o))
	if err != nil {
		return fmt.Sprintf("entries: %d", len(o))
	}
	return strings.TrimSuffix(string(yamlBytes), "\n")
}

type getOptions struct {
	ns                  *kvv1pb.Namespace
	nsLabel             string
	nsFlagHint          string
	key                 string
	outputDir           string
	maxPayloadSizeBytes *int64
	resolver            *protoregistry.Types
	allowLegacyFallback bool
	warnOnce            *sync.Once
	errW                io.Writer
}

type getCmdFlags struct {
	outputDir           string
	maxPayloadSizeBytes int64
	render              renderFlags
}

func validateKey(key string) error {
	if key == "" {
		return fmt.Errorf("key must not be empty")
	}
	for i := 0; i < len(key); i++ {
		c := key[i]
		if c < 0x20 || c == 0x7f {
			return fmt.Errorf("key %q contains disallowed control character 0x%02x", key, c)
		}
		if c == '*' || c == '?' || c == '#' || c == '$' {
			return fmt.Errorf("key %q contains disallowed Zenoh wildcard/reserved character %q (use 'inctl kv list --key_expr=%q' to search with wildcards)", key, string(c), key)
		}
	}
	return nil
}

func validateOutputDir(path string) error {
	if path == "" {
		return fmt.Errorf("--output_dir must not be empty")
	}
	clean := filepath.Clean(path)
	for cur := clean; ; {
		info, err := os.Stat(cur)
		if err != nil && !os.IsNotExist(err) {
			return fmt.Errorf("cannot inspect --output_dir %q: %w", path, err)
		}
		if err == nil {
			if info.IsDir() {
				return nil
			}
			if cur == clean {
				return fmt.Errorf("--output_dir %q exists and is not a directory", path)
			}
			return fmt.Errorf("ancestor path %q for --output_dir %q is not a directory", cur, path)
		}
		parent := filepath.Dir(cur)
		if parent == cur {
			return nil
		}
		cur = parent
	}
}

func sanitizeSlug(s string, maxLen int) string {
	var b strings.Builder
	b.Grow(min(len(s), maxLen))
	for i := 0; i < len(s); i++ {
		c := s[i]
		if isASCIIAlphaNum(c) || c == '-' || c == '.' {
			b.WriteByte(c)
		} else {
			b.WriteByte('_')
		}
	}
	slug := strings.Trim(b.String(), "_.")
	if len(slug) > maxLen {
		slug = strings.TrimRight(slug[:maxLen], "_.")
	}
	if slug == "" {
		return "key"
	}
	return slug
}

func outputFilename(namespaceLabel, key string, rendered bool) string {
	sum := sha256.Sum256([]byte(namespaceLabel + "\x00" + key))
	nsSlug := sanitizeSlug(namespaceLabel, maxNamespaceSlugLen)
	keySlug := sanitizeSlug(key, maxKeySlugLen)
	ext := ".bin"
	if rendered {
		ext = ".txtpb"
	}
	return fmt.Sprintf("%s__%s__%x%s", nsSlug, keySlug, sum[:4], ext)
}

func parseV1GetResponse(v1Resp *kvv1pb.GetResponse, key string, maxPayloadSizeBytes *int64) (*getResult, error) {
	omitted := v1Resp.GetValueSizeExceedsThreshold() || (maxPayloadSizeBytes != nil && *maxPayloadSizeBytes == 0)

	var typeURL string
	var anyVal *anypb.Any
	var data []byte
	switch v := v1Resp.GetValue().(type) {
	case *kvv1pb.GetResponse_AnyValue:
		typeURL = v.AnyValue.GetTypeUrl()
		if !omitted {
			anyVal = v.AnyValue
			var err error
			data, err = proto.Marshal(v.AnyValue)
			if err != nil {
				return nil, fmt.Errorf("failed to marshal Any value for key %q: %w", key, err)
			}
		}
	case *kvv1pb.GetResponse_BytesValue:
		if !omitted {
			data = v.BytesValue
		}
	default:
		return nil, fmt.Errorf("KVStore v1 response for key %q contained no value", key)
	}

	if omitted {
		return &getResult{
			typeURL:        typeURL,
			size:           v1Resp.GetValueSizeBytes(),
			payloadOmitted: true,
		}, nil
	}

	size := v1Resp.GetValueSizeBytes()
	if size == 0 {
		size = int64(len(data))
	}
	return &getResult{
		typeURL:  typeURL,
		size:     size,
		anyValue: anyVal,
		data:     data,
	}, nil
}

func formatNotFoundListHint(key, nsFlagHint string) string {
	trimmed := strings.TrimRight(key, "/")
	leaf := trimmed
	if idx := strings.LastIndex(trimmed, "/"); idx >= 0 {
		leaf = trimmed[idx+1:]
	}
	if leaf == "" || strings.ContainsAny(leaf, "*$?#[]'\" \t\n\r") {
		return fmt.Sprintf("inctl kv list%s", nsFlagHint)
	}
	// Zenoh requires '$*' (not bare '*') for in-segment wildcards and '**' to
	// match across '/' boundaries; single quotes prevent shell expansion of '$*'.
	return fmt.Sprintf("inctl kv list%s --key_expr='**/$*%s$*'", nsFlagHint, leaf)
}

func getLegacyValue(ctx context.Context, conn *grpc.ClientConn, opts getOptions) (*getResult, error) {
	if opts.warnOnce != nil {
		opts.warnOnce.Do(func() {
			fmt.Fprintln(opts.errW, "Warning: KVStore v1 service is not available on this workcell; falling back to legacy KVStore (server-side --max_payload_size_bytes filtering is unavailable; enforcing limit client-side after fetching).")
		})
	}

	legacyClient := kvpb.NewKVStoreClient(conn)
	legacyResp, err := legacyClient.Get(ctx, &kvpb.GetRequest{Key: opts.key})
	if err != nil {
		if status.Code(err) == codes.NotFound {
			return nil, fmt.Errorf("key %q not found (legacy KVStore fallback); run: inctl kv list: %w", opts.key, err)
		}
		if isDeadlineExceeded(err) {
			return nil, formatDeadlineExceededError(fmt.Sprintf("failed to get key %q (legacy KVStore fallback)", opts.key), "", err)
		}
		return nil, fmt.Errorf("failed to get key %q (legacy KVStore fallback): %w", opts.key, err)
	}
	anyVal := legacyResp.GetValue()
	data, err := proto.Marshal(anyVal)
	if err != nil {
		return nil, fmt.Errorf("failed to marshal Any value for key %q: %w", opts.key, err)
	}
	size := int64(len(data))
	if opts.maxPayloadSizeBytes != nil && (*opts.maxPayloadSizeBytes == 0 || size > *opts.maxPayloadSizeBytes) {
		return &getResult{
			typeURL:        anyVal.GetTypeUrl(),
			size:           size,
			payloadOmitted: true,
		}, nil
	}
	return &getResult{
		typeURL:  anyVal.GetTypeUrl(),
		size:     size,
		anyValue: anyVal,
		data:     data,
	}, nil
}

func getValue(ctx context.Context, conn *grpc.ClientConn, opts getOptions) (*getResult, error) {
	v1Client := kvv1pb.NewKVStoreClient(conn)
	req := &kvv1pb.GetRequest{
		Namespace:                 opts.ns,
		Key:                       opts.key,
		PayloadSizeThresholdBytes: opts.maxPayloadSizeBytes,
	}
	v1Resp, err := v1Client.Get(ctx, req)
	if err == nil {
		return parseV1GetResponse(v1Resp, opts.key, opts.maxPayloadSizeBytes)
	}
	if !isUnimplemented(err) {
		if status.Code(err) == codes.NotFound {
			return nil, fmt.Errorf("key %q not found; run: %s (or check --namespace / --custom_prefix): %w", opts.key, formatNotFoundListHint(opts.key, opts.nsFlagHint), err)
		}
		if isDeadlineExceeded(err) {
			return nil, formatDeadlineExceededError(fmt.Sprintf("failed to get key %q", opts.key), "", err)
		}
		return nil, fmt.Errorf("failed to get key %q: %w", opts.key, err)
	}
	if !opts.allowLegacyFallback {
		return nil, fmt.Errorf("KVStore v1 service is not available on this workcell; non-local --namespace and --custom_prefix require KVStore v1 (omit --namespace or use --namespace=local for the legacy store): %w", err)
	}
	return getLegacyValue(ctx, conn, opts)
}

func savePayloadToDir(outputDir, namespaceLabel, key string, data []byte, rendered bool) (string, error) {
	if err := os.MkdirAll(outputDir, 0o755); err != nil {
		return "", fmt.Errorf("failed to create --output_dir %q: %w", outputDir, err)
	}
	outPath := filepath.Join(outputDir, outputFilename(namespaceLabel, key, rendered))
	tmpFile, err := os.CreateTemp(outputDir, ".inctl-kv-*.tmp")
	if err != nil {
		return "", fmt.Errorf("failed to create temp file in %q: %w", outputDir, err)
	}
	tmpPath := tmpFile.Name()
	cleanup := true
	defer func() {
		if cleanup {
			_ = os.Remove(tmpPath)
		}
	}()
	if _, err := tmpFile.Write(data); err != nil {
		_ = tmpFile.Close()
		return "", fmt.Errorf("failed to write value to %q: %w", outPath, err)
	}
	if err := tmpFile.Chmod(0o644); err != nil {
		_ = tmpFile.Close()
		return "", fmt.Errorf("failed to set permissions on %q: %w", outPath, err)
	}
	if err := tmpFile.Close(); err != nil {
		return "", fmt.Errorf("failed to close temp file for %q: %w", outPath, err)
	}
	if err := os.Rename(tmpPath, outPath); err != nil {
		return "", fmt.Errorf("failed to write value to %q: %w", outPath, err)
	}
	cleanup = false
	return outPath, nil
}

func writeGetOutputs(prtr printer.CommandPrinter, outputType printer.OutputType, entries []getOutput) {
	switch outputType {
	case printer.OutputTypeJSON:
		if entries == nil {
			entries = []getOutput{}
		}
		prtr.Println(getJSONOutput{Entries: entries})
	case printer.OutputTypeNDJSON:
		for _, entry := range entries {
			prtr.Println(entry)
		}
	default:
		prtr.Println(getYAMLOutput(entries))
	}
}

func populateEntryValue(entry *getOutput, opts getOptions, res *getResult) error {
	textproto, rendered, err := renderAnyAsTextproto(res.anyValue, opts.resolver)
	if err != nil {
		return err
	}
	if opts.outputDir != "" {
		fileBytes := res.data
		entry.OutputFileFormat = outputFormatBinary
		if rendered {
			fileBytes = []byte(textproto)
			entry.OutputFileFormat = outputFormatTextproto
		}
		outPath, err := savePayloadToDir(opts.outputDir, opts.nsLabel, opts.key, fileBytes, rendered)
		if err != nil {
			return err
		}
		entry.OutputPath = outPath
		return nil
	}
	if rendered {
		entry.ValueProto = &textproto
		return nil
	}
	raw := base64.StdEncoding.EncodeToString(res.data)
	entry.ValueRaw = &raw
	return nil
}

func fetchKeyEntry(ctx context.Context, conn *grpc.ClientConn, opts getOptions) (getOutput, error) {
	res, err := getValue(ctx, conn, opts)
	if err != nil {
		return getOutput{Key: opts.key, Error: err.Error()}, err
	}
	size := res.size
	entry := getOutput{
		Key:            opts.key,
		Type:           res.typeURL,
		Size:           &size,
		PayloadOmitted: res.payloadOmitted,
	}
	if !res.payloadOmitted {
		if err := populateEntryValue(&entry, opts, res); err != nil {
			entry.Error = err.Error()
			return entry, err
		}
	}
	return entry, nil
}

func fetchKeys(ctx context.Context, conn *grpc.ClientConn, keys []string, baseOpts getOptions) ([]getOutput, []error) {
	entries := make([]getOutput, len(keys))
	errs := make([]error, len(keys))
	workerCount := min(len(keys), maxConcurrentGetRPCs)
	if workerCount <= 1 {
		for idx, key := range keys {
			opts := baseOpts
			opts.key = key
			entries[idx], errs[idx] = fetchKeyEntry(ctx, conn, opts)
		}
		return entries, errs
	}

	jobs := make(chan int, len(keys))
	for idx := range keys {
		jobs <- idx
	}
	close(jobs)

	var wg sync.WaitGroup
	wg.Add(workerCount)
	for range workerCount {
		go func() {
			defer wg.Done()
			for idx := range jobs {
				opts := baseOpts
				opts.key = keys[idx]
				entries[idx], errs[idx] = fetchKeyEntry(ctx, conn, opts)
			}
		}()
	}
	wg.Wait()
	return entries, errs
}

func resolveGetThreshold(flags *getCmdFlags, outputDirExplicit bool) (int64, error) {
	if flags.maxPayloadSizeBytes < 0 {
		return 0, fmt.Errorf("--max_payload_size_bytes must be non-negative, got %d", flags.maxPayloadSizeBytes)
	}
	if flags.outputDir == "" {
		if outputDirExplicit {
			return 0, fmt.Errorf("--output_dir must not be empty")
		}
		return flags.maxPayloadSizeBytes, nil
	}
	if flags.maxPayloadSizeBytes > 0 {
		if err := validateOutputDir(flags.outputDir); err != nil {
			return 0, err
		}
	}
	return flags.maxPayloadSizeBytes, nil
}

func writeOmittedPayloadHints(errW io.Writer, entries []getOutput, threshold int64) {
	if threshold <= 0 {
		return
	}
	for _, entry := range entries {
		if !entry.PayloadOmitted || entry.Error != "" {
			continue
		}
		if entry.Size != nil && *entry.Size > threshold {
			fmt.Fprintf(errW, "Payload for key %q (%d bytes) exceeded --max_payload_size_bytes=%d and was omitted; rerun with --max_payload_size_bytes=%d to download.\n", entry.Key, *entry.Size, threshold, *entry.Size)
		} else {
			fmt.Fprintf(errW, "Payload for key %q exceeded --max_payload_size_bytes=%d and was omitted; rerun with a larger --max_payload_size_bytes to download.\n", entry.Key, threshold)
		}
	}
}

func runGet(cmd *cobra.Command, kf *kvFlags, flags *getCmdFlags, keys []string) error {
	if err := kf.validateTimeout(); err != nil {
		return err
	}
	for _, key := range keys {
		if err := validateKey(key); err != nil {
			return err
		}
	}

	maxPayloadExplicit := cmd.Flags().Changed("max_payload_size_bytes")
	threshold, err := resolveGetThreshold(flags, cmd.Flags().Changed("output_dir"))
	if err != nil {
		return err
	}

	ns, allowLegacyFallback, err := kf.resolveNamespace()
	if err != nil {
		return err
	}

	resolver, err := flags.render.buildResolver(cmd)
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

	var warnOnce *sync.Once
	if maxPayloadExplicit {
		warnOnce = &sync.Once{}
	}
	baseOpts := getOptions{
		ns:                  ns,
		nsLabel:             kf.namespaceLabel(),
		nsFlagHint:          kf.namespaceFlagHint(),
		outputDir:           flags.outputDir,
		maxPayloadSizeBytes: &threshold,
		resolver:            resolver,
		allowLegacyFallback: allowLegacyFallback,
		warnOnce:            warnOnce,
		errW:                cmd.ErrOrStderr(),
	}
	entries, errs := fetchKeys(ctx, conn, keys, baseOpts)

	writeGetOutputs(prtr, printer.GetFlagOutputType(cmd), entries)
	writeOmittedPayloadHints(cmd.ErrOrStderr(), entries, threshold)
	return errors.Join(errs...)
}

func newGetCmd(kf *kvFlags) *cobra.Command {
	flags := &getCmdFlags{}

	cmd := &cobra.Command{
		Use:   "get <key>...",
		Short: "Get the values of one or more keys from the KV store.",
		Long: `Get the values and metadata of one or more keys from the KV store on a workcell.

Payloads up to 10,000 bytes are fetched by default (pass --max_payload_size_bytes
to raise the limit, or 0 for metadata-only mode). Protobuf google.protobuf.Any
values whose descriptor is available (bundled google.protobuf well-known types
or files passed via --descriptor_set) are rendered as textproto unless
--enable_textproto_rendering=false.

When --output_dir is omitted, values are included inline in stdout (value_proto
for textproto, or base64-encoded value_raw for binary/unknown types). When
--output_dir is provided, payloads are saved using flat collision-free filenames
(<namespace>__<slug>__<hash>.txtpb for textproto or .bin for binary) and
missing directories in --output_dir are created automatically.
When multiple keys are requested, keys are fetched concurrently (up to 8 in-flight
RPCs) best-effort and any per-key errors are reported in input order before
exiting non-zero.
Supports global -o/--output formats: text (YAML list, default), json, and ndjson.`,
		Example: `  # Inspect key metadata (type and size) without downloading payloads:
  inctl kv get sensors/cam0 sensors/cam1 --max_payload_size_bytes=0 --org=<org> --cluster=<cluster> -o json

  # Fetch one or more keys (up to 10,000 bytes each) inline to stdout:
  inctl kv get sensors/cam0 sensors/cam1 --address=localhost:17080

  # Fetch keys into a directory with custom proto descriptors for textproto rendering:
  inctl kv get calibration/rig --org=<org> --solution=<solution> --namespace=global_replicated --max_payload_size_bytes=5242880 --descriptor_set=./types.fds --output_dir=./kv_dump`,
		Args: cobra.MinimumNArgs(1),
		RunE: func(cmd *cobra.Command, args []string) error {
			return runGet(cmd, kf, flags, args)
		},
	}

	cmd.Flags().StringVar(&flags.outputDir, "output_dir", "", "Directory where fetched values will be saved (created if missing; if omitted, values are included inline in stdout).")
	cmd.Flags().Int64Var(&flags.maxPayloadSizeBytes, "max_payload_size_bytes", defaultMaxPayloadSizeBytes, "Maximum value size in bytes to fetch per key. If exceeded (or 0), payload is omitted and only metadata is printed.")
	flags.render.addFlags(cmd)

	return cmd
}
