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

// Package bundle contains the entry point for `inbuild scene_object bundle`.
package bundle

import (
	"context"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"

	"intrinsic/assets/scene_objects/build_defs/sceneobjectgen"
	"intrinsic/scene/gzfile/gzffile"
	"intrinsic/scene/util/go/sceneobjectdirectory"

	"github.com/spf13/cobra"

	sopb "intrinsic/scene/proto/v1/scene_object_go_proto"
)

var (
	flagInputDir string
	flagManifest string
	flagOutput   string
)

// BundleCmd creates SceneObject Asset bundles from unpacked directories.
var BundleCmd *cobra.Command

// resetBundleCommand resets global flag variables so unit tests stay isolated.
func resetBundleCommand() {
	flagInputDir = ""
	flagManifest = ""
	flagOutput = "scene_object.bundle.tar"

	BundleCmd = &cobra.Command{
		Use:   "bundle",
		Short: "Creates SceneObject bundles",
		Long:  "Creates SceneObject Asset bundles for Flowstate from an unpacked directory.",
		Args:  cobra.NoArgs,
		RunE:  run,
	}

	BundleCmd.Flags().StringVar(&flagInputDir, "input_dir", "", "Path to an unpacked SceneObject directory (required).")
	BundleCmd.Flags().StringVar(&flagManifest, "manifest", "", "Path to a SceneObjectManifest textproto file.")
	BundleCmd.Flags().StringVar(&flagOutput, "output", "scene_object.bundle.tar", "Path to write the SceneObject bundle to.")
}

func run(cmd *cobra.Command, _ []string) error {
	if flagInputDir == "" {
		return fmt.Errorf("--input_dir is required")
	}
	if flagManifest == "" {
		return fmt.Errorf("--manifest is required")
	}
	if flagOutput == "" {
		return fmt.Errorf("--output must not be empty")
	}

	return createSceneObjectBundle(cmd.Context(), flagInputDir, flagManifest, flagOutput)
}

func createSceneObjectBundle(ctx context.Context, inputDir, manifestPath, outputBundlePath string) error {
	root, err := os.OpenRoot(inputDir)
	if err != nil {
		return fmt.Errorf("opening SceneObject directory %q: %w", inputDir, err)
	}
	defer root.Close()

	soDir, err := sceneobjectdirectory.Read(root.FS(), nil)
	if err != nil {
		return fmt.Errorf("reading SceneObject directory %q: %w", inputDir, err)
	}

	tmpDir, err := os.MkdirTemp("", "scene_object_gzf_")
	if err != nil {
		return fmt.Errorf("creating temporary directory: %w", err)
	}
	defer os.RemoveAll(tmpDir)

	gzfPath := filepath.Join(tmpDir, "scene_object.gzf")
	if err := writeTempGZF(gzfPath, soDir.SceneObject, soDir.Geometries); err != nil {
		return fmt.Errorf("writing temporary GZF archive: %w", err)
	}

	return sceneobjectgen.CreateSceneObjectBundle(ctx, &sceneobjectgen.CreateSceneObjectBundleOptions{
		ManifestPath:         manifestPath,
		OutputBundlePath:     outputBundlePath,
		GzfGeometryFilePaths: []string{gzfPath},
	})
}

func writeTempGZF(gzfPath string, so *sopb.SceneObject, geometries fs.FS) error {
	f, err := os.Create(gzfPath)
	if err != nil {
		return fmt.Errorf("creating temporary GZF file %q: %w", gzfPath, err)
	}
	if err := gzffile.Write(f, so, geometries); err != nil {
		_ = f.Close()
		return err
	}
	if err := f.Close(); err != nil {
		return fmt.Errorf("closing temporary GZF file %q: %w", gzfPath, err)
	}
	return nil
}

func init() {
	resetBundleCommand()
}
