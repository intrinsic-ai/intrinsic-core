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
	"fmt"
	"io"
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
	includeGeometries bool
	includeUserData   bool
	fdsFile           string
}

var exportFormatByName = map[string]exportpb.ExportRequest_ExportFormat{
	"sdf": exportpb.ExportRequest_EXPORT_FORMAT_SDF,
	"glb": exportpb.ExportRequest_EXPORT_FORMAT_GLB,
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
		return nil, fmt.Errorf("invalid --format %q, want \"sdf\" or \"glb\"", opts.format)
	}
	if opts.outputFile == "" {
		if format == exportpb.ExportRequest_EXPORT_FORMAT_GLB {
			return nil, fmt.Errorf("--output_file is required when --format=glb")
		}
		if opts.includeGeometries {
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
	if format != exportpb.ExportRequest_EXPORT_FORMAT_SDF {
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

// writeExportResponse writes the returned export payload to outputFile or stdout.
func writeExportResponse(stdout io.Writer, outputFile string, resp *exportpb.ExportResponse) error {
	switch data := resp.GetData().(type) {
	case *exportpb.ExportResponse_ZipArchive:
		return writeBinaryExportFile(outputFile, data.ZipArchive)
	case *exportpb.ExportResponse_Glb:
		return writeBinaryExportFile(outputFile, data.Glb)
	case *exportpb.ExportResponse_Sdf:
		if outputFile != "" {
			if err := os.WriteFile(outputFile, []byte(data.Sdf), 0o644); err != nil {
				return fmt.Errorf("writing export output to %q: %w", outputFile, err)
			}
			return nil
		}
		if _, err := fmt.Fprint(stdout, data.Sdf); err != nil {
			return fmt.Errorf("writing SDF to stdout: %w", err)
		}
		return nil
	default:
		return fmt.Errorf("export response did not contain export data")
	}
}

func newExportCmd() *cobra.Command {
	opts := &exportOptions{}
	cmd := &cobra.Command{
		Use:   "export",
		Short: "Exports a SceneObject proto to SDF or GLB.",
		Long: `Exports a local SceneObject proto file (.pbtxt, .textproto, .txtpb, .binpb, .pb,
or .json) to SDF or binary glTF (GLB) using the SceneObjectExport service of a
running solution.

For --format=sdf, --include_geometries defaults to true and writes a zip archive
to --output_file. Set --include_geometries=false for plain-text SDF, which writes
to stdout if --output_file is omitted. For --format=glb, only visual geometries
are included; --output_file is required and --include_geometries,
--include_user_data, and --fds_file are ignored.`,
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

			return writeExportResponse(cmd.OutOrStdout(), opts.outputFile, resp)
		},
	}

	cmd.Flags().StringVar(&opts.inputFile, "input_file", "", "Path to the local SceneObject proto file (.pbtxt, .textproto, .txtpb, .binpb, .pb, or .json).")
	cmd.Flags().StringVar(&opts.format, "format", "sdf", "Export format (\"sdf\" or \"glb\").")
	cmd.Flags().StringVar(&opts.outputFile, "output_file", "", "Output file path. Required for glb and for sdf when --include_geometries=true; defaults to stdout for plain-text sdf.")
	cmd.Flags().BoolVar(&opts.includeGeometries, "include_geometries", true, "Whether to include geometries in SDF exports (ignored for glb).")
	cmd.Flags().BoolVar(&opts.includeUserData, "include_user_data", false, "Whether to include user data in SDF exports (ignored for glb).")
	cmd.Flags().StringVar(&opts.fdsFile, "fds_file", "", "Optional binary FileDescriptorSet proto (.binpb) for user data when --include_user_data=true (ignored for glb).")
	if err := cmd.MarkFlagRequired("input_file"); err != nil {
		panic(fmt.Sprintf("marking flag %q required: %v", "input_file", err))
	}
	return cmd
}
