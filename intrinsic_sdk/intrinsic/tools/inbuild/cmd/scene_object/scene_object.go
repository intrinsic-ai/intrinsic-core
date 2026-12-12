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

// Package sceneobject defines the `inbuild scene_object` command.
package sceneobject

import (
	"intrinsic/tools/inbuild/cmd/scene_object/bundle"

	"github.com/spf13/cobra"
)

// SceneObjectCmd organizes commands for building SceneObject Assets.
var SceneObjectCmd = &cobra.Command{
	Use:   "scene_object",
	Short: "Commands for building SceneObject Assets",
	Long:  "Commands for building SceneObject Assets for Flowstate.",
}

func init() {
	SceneObjectCmd.AddCommand(bundle.BundleCmd)
}
