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

package serviceaccount

import (
	"fmt"

	"intrinsic/tools/inctl/util/accounts/accounts"

	"github.com/spf13/cobra"
	"google.golang.org/protobuf/types/known/fieldmaskpb"

	rmpb "intrinsic/kubernetes/accounts/service/api/resourcemanager/v1/resourcemanager_go_proto"
)

var renameCmdHelp = `
Change the display name of a service account.

Example:

		inctl service-account rename --org=exampleorg --id=sa-9m4e2mr0ui3e8a215n4g --display-name="Line 2 server"
`

var renameCmd = &cobra.Command{
	Use:   "rename",
	Short: "Change the display name of a service account.",
	Long:  renameCmdHelp,
	Args:  cobra.NoArgs,
	RunE: func(cmd *cobra.Command, args []string) error {
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		name, err := serviceAccountName(org, flagID)
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewResourceManagerV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		req := &rmpb.UpdateServiceAccountRequest{
			ServiceAccount: &rmpb.ServiceAccount{
				Name:        name,
				DisplayName: flagDisplayName,
			},
			UpdateMask: &fieldmaskpb.FieldMask{Paths: []string{"display_name"}},
		}
		debugPrint(cmd, req)
		sa, err := cl.UpdateServiceAccount(ctx, req)
		if err != nil {
			return fmt.Errorf("failed to rename service account: %w", err)
		}
		debugPrint(cmd, sa)
		fmt.Fprintf(cmd.OutOrStdout(), "Renamed service account %s to %q.\n", lastSegment(name), sa.GetDisplayName())
		return nil
	},
}

func init() {
	renameCmd.Flags().StringVar(&flagID, "id", "", "The ID (sa-<id>) or resource name of the service account.")
	renameCmd.Flags().StringVar(&flagDisplayName, "display-name", "", "The new display name of the service account.")
	renameCmd.MarkFlagRequired("id")
	renameCmd.MarkFlagRequired("display-name")
	serviceAccountCmd.AddCommand(renameCmd)
}
