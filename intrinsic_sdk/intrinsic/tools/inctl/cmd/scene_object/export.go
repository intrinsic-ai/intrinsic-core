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

package sceneobject

import (
	"archive/zip"
	"bytes"
	"fmt"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"strings"

	"github.com/spf13/cobra"
	"google.golang.org/protobuf/encoding/protojson"
	"google.golang.org/protobuf/encoding/prototext"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/types/descriptorpb"

	exportpb "intrinsic/scene/proto/v1/export_go_proto"
	soepb "intrinsic/scene/proto/v1/scene_object_export_go_proto"
	sopb "intrinsic/scene/proto/v1/scene_object_go_proto"
)

type exportOptions struct {
	inputFile         string
	format            string
	outputFile        string
	outputDir         string
	includeGeometries bool
	includeUserData   bool
	fdsFile           string
}

var exportFormatByName = map[string]exportpb.ExportRequest_ExportFormat{
	"sdf":       exportpb.ExportRequest_EXPORT_FORMAT_SDF,
	"glb":       exportpb.ExportRequest_EXPORT_FORMAT_GLB,
	"textproto": exportpb.ExportRequest_EXPORT_FORMAT_TEXTPROTO,
}

var extToSceneObjectUnmarshal = map[string]func([]byte, proto.Message) error{
	".pbtxt":     prototext.Unmarshal,
	".textproto": prototext.Unmarshal,
	".txtpb":     prototext.Unmarshal,
	".binpb":     proto.Unmarshal,
	".pb":        proto.Unmarshal,
	".json":      protojson.Unmarshal,
}

// readSceneObjectFile loads and parses a SceneObject proto based on path's extension.
func readSceneObjectFile(path string) (*sopb.SceneObject, error) {
	ext := filepath.Ext(path)
	unmarshal, ok := extToSceneObjectUnmarshal[strings.ToLower(ext)]
	if !ok {
		return nil, fmt.Errorf("unsupported --input_file extension %q for %q, want .pbtxt, .textproto, .txtpb, .binpb, .pb, or .json", ext, path)
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("reading input file %q: %w", path, err)
	}
	sceneObj := &sopb.SceneObject{}
	if err := unmarshal(raw, sceneObj); err != nil {
		return nil, fmt.Errorf("parsing scene object from %q: %w", path, err)
	}
	return sceneObj, nil
}

// readFileDescriptorSet reads a binary FileDescriptorSet proto from path.
func readFileDescriptorSet(path string) (*descriptorpb.FileDescriptorSet, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("reading fds file %q: %w", path, err)
	}
	fds := &descriptorpb.FileDescriptorSet{}
	if err := proto.Unmarshal(raw, fds); err != nil {
		return nil, fmt.Errorf("parsing file descriptor set from %q: %w", path, err)
	}
	return fds, nil
}

// buildExportRequest validates CLI flags and builds an ExportRequest from local files.
func buildExportRequest(opts *exportOptions) (*exportpb.ExportRequest, error) {
	if opts.inputFile == "" {
		return nil, fmt.Errorf("--input_file is required")
	}

	format, ok := exportFormatByName[strings.ToLower(opts.format)]
	if !ok {
		return nil, fmt.Errorf("invalid --format %q, want \"sdf\", \"glb\", or \"textproto\"", opts.format)
	}
	if opts.outputFile != "" && opts.outputDir != "" {
		return nil, fmt.Errorf("--output_file and --output_dir are mutually exclusive")
	}
	isTextprotoArchive := format == exportpb.ExportRequest_EXPORT_FORMAT_TEXTPROTO && opts.includeGeometries
	if opts.outputDir != "" && !isTextprotoArchive {
		return nil, fmt.Errorf("--output_dir is only supported with --format=textproto when --include_geometries=true")
	}
	if isTextprotoArchive {
		if opts.outputFile == "" && opts.outputDir == "" {
			return nil, fmt.Errorf("--output_file or --output_dir is required when --format=textproto and --include_geometries=true")
		}
	} else if opts.outputFile == "" {
		if format == exportpb.ExportRequest_EXPORT_FORMAT_GLB {
			return nil, fmt.Errorf("--output_file is required when --format=glb")
		}
		if format == exportpb.ExportRequest_EXPORT_FORMAT_SDF && opts.includeGeometries {
			return nil, fmt.Errorf("--output_file is required when --format=sdf and --include_geometries=true")
		}
	}

	sceneObj, err := readSceneObjectFile(opts.inputFile)
	if err != nil {
		return nil, err
	}

	req := &exportpb.ExportRequest{
		Input: &exportpb.ExportRequest_SceneObject{
			SceneObject: &exportpb.ExportRequest_SceneObjectPayload{Proto: sceneObj},
		},
		Format: format,
	}
	if format == exportpb.ExportRequest_EXPORT_FORMAT_GLB {
		return req, nil
	}

	req.IncludeGeometries = opts.includeGeometries
	req.IncludeUserData = opts.includeUserData
	if opts.fdsFile != "" {
		fds, err := readFileDescriptorSet(opts.fdsFile)
		if err != nil {
			return nil, err
		}
		req.Fds = fds
	}
	return req, nil
}

func writeBinaryExportFile(outputFile string, payload []byte) error {
	if outputFile == "" {
		return fmt.Errorf("--output_file is required to write binary export output")
	}
	if err := os.WriteFile(outputFile, payload, 0o644); err != nil {
		return fmt.Errorf("writing export output to %q: %w", outputFile, err)
	}
	return nil
}

// extractZipToDir unpacks a zip archive payload into outputDir using os.Root confinement.
func extractZipToDir(zipBytes []byte, outputDir string) (retErr error) {
	if outputDir == "" {
		return fmt.Errorf("--output_dir is required to extract textproto archive output")
	}
	if len(zipBytes) == 0 {
		return fmt.Errorf("export response contained an empty textproto archive")
	}
	_, statErr := os.Stat(outputDir)
	existed := statErr == nil
	if err := os.MkdirAll(outputDir, 0o755); err != nil {
		return fmt.Errorf("creating output directory %q: %w", outputDir, err)
	}
	if !existed {
		defer func() {
			if retErr != nil {
				_ = os.RemoveAll(outputDir)
			}
		}()
	}
	root, err := os.OpenRoot(outputDir)
	if err != nil {
		return fmt.Errorf("opening output directory %q: %w", outputDir, err)
	}
	defer root.Close()
	if err := extractZip(bytes.NewReader(zipBytes), int64(len(zipBytes)), root, defaultMaxZipEntryBytes, defaultMaxZipTotalBytes); err != nil {
		return fmt.Errorf("extracting textproto archive into %q: %w", outputDir, err)
	}
	return nil
}

func writeTextExport(stdout io.Writer, outputFile, label, payload string) error {
	if outputFile != "" {
		if err := os.WriteFile(outputFile, []byte(payload), 0o644); err != nil {
			return fmt.Errorf("writing export output to %q: %w", outputFile, err)
		}
		return nil
	}
	if _, err := fmt.Fprint(stdout, payload); err != nil {
		return fmt.Errorf("writing %s to stdout: %w", label, err)
	}
	return nil
}

// writeExportResponse writes the returned export payload to outputFile, outputDir, or stdout.
func writeExportResponse(stdout io.Writer, outputFile, outputDir string, resp *exportpb.ExportResponse) error {
	if outputDir != "" {
		archive, ok := resp.GetData().(*exportpb.ExportResponse_ZipArchive)
		if !ok || archive == nil {
			return fmt.Errorf("export response did not contain a zip archive for --output_dir")
		}
		return extractZipToDir(archive.ZipArchive, outputDir)
	}
	switch data := resp.GetData().(type) {
	case *exportpb.ExportResponse_ZipArchive:
		return writeBinaryExportFile(outputFile, data.ZipArchive)
	case *exportpb.ExportResponse_Glb:
		return writeBinaryExportFile(outputFile, data.Glb)
	case *exportpb.ExportResponse_Sdf:
		return writeTextExport(stdout, outputFile, "SDF", data.Sdf)
	case *exportpb.ExportResponse_Textproto:
		return writeTextExport(stdout, outputFile, "textproto", data.Textproto)
	default:
		return fmt.Errorf("export response did not contain export data")
	}
}

func newExportCmd() *cobra.Command {
	opts := &exportOptions{}
	cmd := &cobra.Command{
		Use:   "export",
		Short: "Exports a SceneObject proto to SDF, GLB, or textproto.",
		Long: `Exports a local SceneObject proto file (.pbtxt, .textproto, .txtpb, .binpb, .pb,
or .json) to SDF, binary glTF (GLB), or textproto using the SceneObjectExport
service of a running solution.

For --format=sdf, --include_geometries defaults to true and writes a zip archive
to --output_file. Set --include_geometries=false for plain-text SDF, which writes
to stdout if --output_file is omitted. For --format=glb, only visual geometries
are included; --output_file is required and --include_geometries,
--include_user_data, and --fds_file are ignored. For --format=textproto, --include_geometries defaults to true and requires either
--output_file (writes zip archive) or --output_dir (unpacks scene_object.pbtxt
and geometries/); when --include_geometries=false, plain deterministic
textproto writes to --output_file or stdout.`,
		Args: cobra.NoArgs,
		RunE: func(cmd *cobra.Command, _ []string) error {
			req, err := buildExportRequest(opts)
			if err != nil {
				return err
			}

			ctx, conn, err := dialCluster(cmd.Context())
			if err != nil {
				return err
			}
			defer conn.Close()

			resp, err := soepb.NewSceneObjectExportClient(conn).Export(ctx, req)
			if err != nil {
				return fmt.Errorf("exporting scene object from %q: %w", opts.inputFile, err)
			}

			return writeExportResponse(cmd.OutOrStdout(), opts.outputFile, opts.outputDir, resp)
		},
	}

	cmd.Flags().StringVar(&opts.inputFile, "input_file", "", "Path to the local SceneObject proto file (.pbtxt, .textproto, .txtpb, .binpb, .pb, or .json).")
	cmd.Flags().StringVar(&opts.format, "format", "sdf", "Export format (\"sdf\", \"glb\", or \"textproto\").")
	cmd.Flags().StringVar(&opts.outputFile, "output_file", "", "Output file path. Required for glb, for sdf when --include_geometries=true, and for textproto when --include_geometries=true (unless --output_dir is set); defaults to stdout for plain-text sdf and textproto.")
	cmd.Flags().StringVar(&opts.outputDir, "output_dir", "", "Output directory path. Supported for --format=textproto when --include_geometries=true; mutually exclusive with --output_file.")
	cmd.Flags().BoolVar(&opts.includeGeometries, "include_geometries", true, "Whether to include geometries in SDF and textproto exports (ignored for glb).")
	cmd.Flags().BoolVar(&opts.includeUserData, "include_user_data", false, "Whether to include user data in SDF and textproto exports (ignored for glb).")
	cmd.Flags().StringVar(&opts.fdsFile, "fds_file", "", "Optional binary FileDescriptorSet proto (.binpb) for user data when --include_user_data=true (ignored for glb).")
	if err := cmd.MarkFlagRequired("input_file"); err != nil {
		panic(fmt.Sprintf("marking flag %q required: %v", "input_file", err))
	}
	return cmd
}

const (
	defaultMaxZipEntryBytes int64 = 512 << 20      // 512 MiB
	defaultMaxZipTotalBytes int64 = int64(2) << 30 // 2 GiB
)

// extractZip validates and unpacks a flat-rooted zip archive into root within size limits.
func extractZip(r io.ReaderAt, size int64, root *os.Root, maxEntryBytes, maxTotalBytes int64) error {
	zr, err := zip.NewReader(r, size)
	if err != nil {
		return fmt.Errorf("opening zip archive: %w", err)
	}
	relPaths, err := validateZipEntries(zr.File, maxEntryBytes, maxTotalBytes)
	if err != nil {
		return err
	}
	var totalWritten int64
	for i, entry := range zr.File {
		relPath := relPaths[i]
		if entry.FileInfo().IsDir() {
			if err := root.MkdirAll(relPath, 0o755); err != nil {
				return fmt.Errorf("creating directory for zip entry %q: %w", entry.Name, err)
			}
			continue
		}
		written, err := extractZipFile(root, entry, relPath, maxEntryBytes, maxTotalBytes-totalWritten)
		if err != nil {
			return err
		}
		totalWritten += written
	}
	return nil
}

// validateZipEntries verifies zip entry modes, relative paths, and unpacked size limits.
func validateZipEntries(entries []*zip.File, maxEntryBytes, maxTotalBytes int64) ([]string, error) {
	relPaths := make([]string, len(entries))
	var declaredTotal uint64
	for i, entry := range entries {
		mode := entry.Mode()
		isDir := mode.IsDir()
		if mode.Type() != 0 && mode.Type() != os.ModeDir {
			return nil, fmt.Errorf("zip entry %q has disallowed file mode %v", entry.Name, mode)
		}
		trimmed := strings.TrimPrefix(strings.TrimSuffix(entry.Name, "/"), "./")
		if strings.ContainsAny(entry.Name, "\x00\\") || !fs.ValidPath(trimmed) || (trimmed == "." && !isDir) {
			return nil, fmt.Errorf("zip entry %q is not a valid relative path", entry.Name)
		}
		relPaths[i] = filepath.FromSlash(trimmed)
		if isDir {
			continue
		}
		limit := min(uint64(maxEntryBytes), uint64(maxTotalBytes)-declaredTotal)
		if entry.UncompressedSize64 > limit {
			return nil, fmt.Errorf("zip entry %q uncompressed size %d exceeds allowed limit %d bytes", entry.Name, entry.UncompressedSize64, limit)
		}
		declaredTotal += entry.UncompressedSize64
	}
	return relPaths, nil
}

// extractZipFile extracts a single zip file entry into root while enforcing size limits.
func extractZipFile(root *os.Root, entry *zip.File, relPath string, maxEntryBytes, remainingBytes int64) (written int64, retErr error) {
	if err := root.MkdirAll(filepath.Dir(relPath), 0o755); err != nil {
		return 0, fmt.Errorf("creating parent directory for zip entry %q: %w", entry.Name, err)
	}
	rc, err := entry.Open()
	if err != nil {
		return 0, fmt.Errorf("opening zip entry %q: %w", entry.Name, err)
	}
	defer rc.Close()

	out, err := root.OpenFile(relPath, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o644)
	if err != nil {
		return 0, fmt.Errorf("creating file for zip entry %q: %w", entry.Name, err)
	}
	defer func() {
		if retErr != nil {
			_ = root.Remove(relPath)
		}
	}()

	// archive/zip rejects any stream exceeding UncompressedSize64 with zip.ErrFormat.
	allowed := min(maxEntryBytes, remainingBytes)
	written, err = io.Copy(out, io.LimitReader(rc, allowed+1))
	if err != nil {
		_ = out.Close()
		return 0, fmt.Errorf("extracting zip entry %q: %w", entry.Name, err)
	}
	if written > allowed {
		_ = out.Close()
		return 0, fmt.Errorf("zip entry %q exceeded allowed unpacked size limit of %d bytes", entry.Name, allowed)
	}
	if err := out.Close(); err != nil {
		return 0, fmt.Errorf("closing file for zip entry %q: %w", entry.Name, err)
	}
	return written, nil
}
