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

package auth

import (
	"fmt"

	"intrinsic/assets/cmdutils"
	"intrinsic/tools/inctl/util/orgutil"

	"github.com/spf13/cobra"
)

const (
	keyRevokeAll = "all"
)

var (
	revokeCmd      *cobra.Command
	revokeCmdFlags *cmdutils.CmdFlags
)

func newRevokeCmd() (*cobra.Command, *cmdutils.CmdFlags) {
	flags := cmdutils.NewCmdFlags()
	cmd := &cobra.Command{
		Use:     "revoke",
		Aliases: []string{"ls"},
		Short:   "Removes local credentials",
		Long:    "Remove selected local credentials. Credentials are currently not revoked on server.",
		Args:    cobra.NoArgs,
		RunE: func(cmd *cobra.Command, _ []string) error {
			return revokeCredentialsE(cmd, flags)
		},
	}

	flags.SetCommand(cmd)
	flags.AddFlagsProjectOrgOptional()
	flags.MarkHidden(orgutil.KeyProject)
	flags.OptionalBool(keyRevokeAll, false, fmt.Sprintf("Revokes all existing credentials. If --%s is omitted, removes all known credentials", orgutil.KeyOrganization))
	flags.OptionalBool(keyBatch, false, "Suppresses command prompts and assume Yes or default as an answer. Use with shell scripts.")
	return cmd, flags
}

func revokeCredentialsE(cmd *cobra.Command, flags *cmdutils.CmdFlags) error {
	isRevokeAll := flags.GetBool(keyRevokeAll)
	credName, isOrg := getConfigurationName(flags)
	if !isRevokeAll && credName == "" {
		return fmt.Errorf("either --%s or --%s needs to be specified", orgutil.KeyOrganization, keyRevokeAll)
	}

	isBatch := flags.GetBool(keyBatch)

	rw := newReadWriterForCmd(cmd)
	if credName == "" && isRevokeAll {
		if !isBatch {
			resp, err := userPrompt(rw, "Are you sure you want to remove all authorizations?", 1, "yes", "NO")
			if err != nil {
				// this error means something terrible happened with terminal, aborting is really only option
				return fmt.Errorf("cannot continue: %w", err)
			}
			if resp != "yes" {
				return fmt.Errorf("aborted by user")
			}
		}
		return authStore.RemoveAllKnownCredentials()
	}
	if !isBatch {
		prompt := fmt.Sprintf("Are you sure you want to revoke all credentials for '%s'", credName)
		resp, err := userPrompt(rw, prompt, 1, "yes", "NO")
		if err != nil {
			return err
		} else if resp != "yes" {
			return fmt.Errorf("aborted by user")
		}
	}
	if isOrg {
		return authStore.RemoveOrganization(credName)
	}
	return authStore.RemoveConfiguration(credName)
}

func getConfigurationName(flags *cmdutils.CmdFlags) (name string, isOrg bool) {
	if orgName := flags.GetFlagOrganization(); orgName != "" {
		return orgutil.QualifiedOrg(flags.GetFlagProject(), orgName), true
	}
	if projectName := flags.GetFlagProject(); projectName != "" {
		return projectName, false
	}
	return "", false
}

func init() {
	revokeCmd, revokeCmdFlags = newRevokeCmd()
	AuthCmd.AddCommand(revokeCmd)
}
