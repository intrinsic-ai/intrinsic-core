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
	"context"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"strings"

	"intrinsic/assets/clientutils"
	"intrinsic/util/grpc/lroutil"

	"github.com/spf13/cobra"
	"google.golang.org/grpc"
	"google.golang.org/protobuf/encoding/prototext"
	"google.golang.org/protobuf/proto"

	lropb "cloud.google.com/go/longrunning/autogen/longrunningpb"

	sopb "intrinsic/scene/proto/v1/scene_object_go_proto"
	soipb "intrinsic/scene/proto/v1/scene_object_import_go_proto"
)

type outputFormat int

const (
	outputFormatTextProto outputFormat = iota + 1
	outputFormatBinaryProto
)

type importOptions struct {
	outputFile       string
	name             string
	scaleFactor      float64
	resolution       string
	linkStructure    string
	includeCollision bool
}

var extToFileType = map[string]soipb.SceneFileData_Type{
	".zip":  soipb.SceneFileData_ZIP_BUNDLE,
	".obj":  soipb.SceneFileData_OBJ,
	".stl":  soipb.SceneFileData_STL,
	".gltf": soipb.SceneFileData_GLTF,
	".glb":  soipb.SceneFileData_GLB,
	".step": soipb.SceneFileData_STEP,
	".stp":  soipb.SceneFileData_STEP,
	".sdf":  soipb.SceneFileData_SDF,
	".usdz": soipb.SceneFileData_USDZ,
	".usda": soipb.SceneFileData_USDA,
	".usdc": soipb.SceneFileData_USDC,
	".usd":  soipb.SceneFileData_USD,
	".x_t":  soipb.SceneFileData_PARASOLID,
	".x_b":  soipb.SceneFileData_PARASOLID,
}

var extToOutputFormat = map[string]outputFormat{
	".pbtxt":     outputFormatTextProto,
	".textproto": outputFormatTextProto,
	".txtpb":     outputFormatTextProto,
	".binpb":     outputFormatBinaryProto,
	".pb":        outputFormatBinaryProto,
}

var resolutionByName = map[string]soipb.GeometryImportResolution_Resolution{
	"coarse": soipb.GeometryImportResolution_COARSE,
	"fine":   soipb.GeometryImportResolution_FINE,
}

var linkStructureByName = map[string]soipb.ImportSceneObjectConfig_LinkStructure{
	"multiple_links": soipb.ImportSceneObjectConfig_LINK_STRUCTURE_MULTIPLE_LINKS,
	"single_link":    soipb.ImportSceneObjectConfig_LINK_STRUCTURE_SINGLE_LINK,
}

// dialCluster connects `scene_object import` to the cluster selected by CLI
// flags. It is a variable so tests can substitute an in-process server.
var dialCluster = func(ctx context.Context) (context.Context, *grpc.ClientConn, error) {
	ctx, conn, _, err := clientutils.DialClusterFromInctl(ctx, flags)
	if err != nil {
		return nil, nil, fmt.Errorf("dialing cluster: %w", err)
	}
	return ctx, conn, nil
}

// buildImportRequest validates CLI flags and reads inputPath into an ImportSceneObjectRequest.
func buildImportRequest(cmd *cobra.Command, opts *importOptions, inputPath string) (*soipb.ImportSceneObjectRequest, outputFormat, error) {
	fileType, ok := extToFileType[strings.ToLower(filepath.Ext(inputPath))]
	if !ok {
		return nil, 0, fmt.Errorf("unsupported scene file extension %q for %q", filepath.Ext(inputPath), inputPath)
	}

	var outFmt outputFormat
	if opts.outputFile != "" {
		outFmt, ok = extToOutputFormat[strings.ToLower(filepath.Ext(opts.outputFile))]
		if !ok {
			return nil, 0, fmt.Errorf("unsupported --output_file extension %q for %q, want .pbtxt, .textproto, .txtpb, .binpb, or .pb", filepath.Ext(opts.outputFile), opts.outputFile)
		}
	}

	cfg := &soipb.ImportSceneObjectConfig{}
	if opts.name != "" {
		cfg.SceneObjectName = proto.String(opts.name)
	}
	if cmd.Flags().Changed("scale_factor") {
		if !(opts.scaleFactor > 0 && !math.IsInf(opts.scaleFactor, 0) && !math.IsNaN(opts.scaleFactor)) {
			return nil, 0, fmt.Errorf("--scale_factor must be a finite positive number, got %v", opts.scaleFactor)
		}
		cfg.LengthUnitConversion = &soipb.LengthUnitConversion{ScaleFactor: opts.scaleFactor}
	}
	if opts.resolution != "" {
		res, ok := resolutionByName[strings.ToLower(opts.resolution)]
		if !ok {
			return nil, 0, fmt.Errorf("invalid --resolution %q, want \"coarse\" or \"fine\"", opts.resolution)
		}
		cfg.GeometryImportResolution = &soipb.GeometryImportResolution{Resolution: res}
	}
	if opts.linkStructure != "" {
		ls, ok := linkStructureByName[strings.ToLower(opts.linkStructure)]
		if !ok {
			return nil, 0, fmt.Errorf("invalid --link_structure %q, want \"multiple_links\" or \"single_link\"", opts.linkStructure)
		}
		cfg.LinkStructure = ls.Enum()
	}
	if !opts.includeCollision {
		cfg.GeometryOperations = &soipb.GeometryOperations{RemoveTypes: []string{"Intrinsic_Collision"}}
	}

	data, err := os.ReadFile(inputPath)
	if err != nil {
		return nil, 0, fmt.Errorf("reading input file %q: %w", inputPath, err)
	}
	return &soipb.ImportSceneObjectRequest{
		File:   &soipb.SceneFileData{Data: data, FileType: fileType},
		Config: cfg,
	}, outFmt, nil
}

// writeSceneObjectFile serializes so in format and writes it to path.
func writeSceneObjectFile(path string, format outputFormat, so *sopb.SceneObject) error {
	var out []byte
	var err error
	switch format {
	case outputFormatBinaryProto:
		out, err = proto.MarshalOptions{Deterministic: true}.Marshal(so)
	default:
		out, err = prototext.MarshalOptions{Multiline: true}.Marshal(so)
	}
	if err != nil {
		return fmt.Errorf("serializing scene object for %q: %w", path, err)
	}
	if err := os.WriteFile(path, out, 0o644); err != nil {
		return fmt.Errorf("writing scene object to %q: %w", path, err)
	}
	return nil
}

func newImportCmd() *cobra.Command {
	opts := &importOptions{}
	cmd := &cobra.Command{
		Use:   "import <input_file>",
		Short: "Imports a scene file into a SceneObject proto.",
		Long: `Imports a CAD, mesh, SDF, USD, or archive scene file into a SceneObject proto
using the SceneObjectImport service of a running solution.

By default, prints multiline textproto to stdout. Pass --output_file to save the
imported SceneObject as textproto (.pbtxt, .textproto, .txtpb) or binary proto
(.binpb, .pb) instead.`,
		Args: cobra.ExactArgs(1),
		RunE: func(cmd *cobra.Command, args []string) error {
			req, outFmt, err := buildImportRequest(cmd, opts, args[0])
			if err != nil {
				return err
			}

			ctx, conn, err := dialCluster(cmd.Context())
			if err != nil {
				return err
			}
			defer conn.Close()

			op, err := soipb.NewSceneObjectImportClient(conn).ImportSceneObject(ctx, req)
			if err != nil {
				return fmt.Errorf("starting scene object import for %q: %w", args[0], err)
			}
			op, err = lroutil.WaitOperation(ctx, lropb.NewOperationsClient(conn), op)
			if err != nil {
				return fmt.Errorf("importing scene object from %q: %w", args[0], err)
			}

			resp := &soipb.ImportSceneObjectResponse{}
			if err := op.GetResponse().UnmarshalTo(resp); err != nil {
				return fmt.Errorf("unpacking import response for %q: %w", args[0], err)
			}
			if resp.GetSceneObject() == nil {
				return fmt.Errorf("import response for %q did not contain a scene object", args[0])
			}

			if opts.outputFile != "" {
				return writeSceneObjectFile(opts.outputFile, outFmt, resp.GetSceneObject())
			}
			if _, err := fmt.Fprint(cmd.OutOrStdout(), prototext.MarshalOptions{Multiline: true}.Format(resp.GetSceneObject())); err != nil {
				return fmt.Errorf("writing scene object to stdout: %w", err)
			}
			return nil
		},
	}

	cmd.Flags().StringVar(&opts.outputFile, "output_file", "", "If set, writes the imported SceneObject proto to this file (.pbtxt, .textproto, .txtpb, .binpb, or .pb) instead of stdout.")
	cmd.Flags().StringVar(&opts.name, "name", "", "Optional name for the imported SceneObject.")
	cmd.Flags().Float64Var(&opts.scaleFactor, "scale_factor", 0, "Optional positive length unit scale factor to convert mesh units to meters.")
	cmd.Flags().StringVar(&opts.resolution, "resolution", "", "Optional CAD tessellation resolution (\"coarse\" or \"fine\").")
	cmd.Flags().StringVar(&opts.linkStructure, "link_structure", "", "Optional link structure (\"multiple_links\" or \"single_link\").")
	cmd.Flags().BoolVar(&opts.includeCollision, "include_collision", true, "Whether to retain collision geometry in the imported SceneObject.")
	return cmd
}

func init() {
	SceneObjectCmd.AddCommand(newImportCmd())
}
