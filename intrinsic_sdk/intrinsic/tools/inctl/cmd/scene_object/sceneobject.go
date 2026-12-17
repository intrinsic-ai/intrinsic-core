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

// Package sceneobject defines the inctl scene_object command group.
package sceneobject

import (
	"intrinsic/assets/cmdutils"
	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/util/cobrautil"
)

var flags *cmdutils.CmdFlags

// SceneObjectCmd is the parent command for scene_object subcommands.
var SceneObjectCmd = cobrautil.ParentOfNestedSubcommands("scene_object", "Import and manage scene objects.")

func init() {
	flags = cmdutils.NewCmdFlags()
	flags.SetCommand(SceneObjectCmd)
	flags.AddFlagsAddressClusterSolution()
	flags.AddFlagsProjectOrg()

	SceneObjectCmd.AddCommand(newExportCmd())
	root.RootCmd.AddCommand(SceneObjectCmd)
}
