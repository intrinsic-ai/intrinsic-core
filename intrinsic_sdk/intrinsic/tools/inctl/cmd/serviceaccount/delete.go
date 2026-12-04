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
	"bufio"
	"errors"
	"fmt"
	"io"
	"strings"
	"time"

	"intrinsic/tools/inctl/util/accounts/accounts"

	"github.com/spf13/cobra"

	rmpb "intrinsic/kubernetes/accounts/service/api/resourcemanager/v1/resourcemanager_go_proto"
)

// deleteOpTimeout is how long to wait for a service account to be deleted.
const deleteOpTimeout = 5 * time.Minute

var flagYes bool

var deleteCmdHelp = `
Delete a service account, including all of its keys and the role bindings
granted to it.

Tokens that were already issued to the service account remain valid until they
expire, within 1 hour.

Example:

		inctl service-account delete --org=exampleorg --id=sa-9m4e2mr0ui3e8a215n4g
`

var deleteCmd = &cobra.Command{
	Use:   "delete",
	Short: "Delete a service account.",
	Long:  deleteCmdHelp,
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
		id := lastSegment(name)
		if !flagYes {
			// TODO: rodrigoq - add GetServiceAccount and use to add display name to prompt
			if err := confirm(cmd, fmt.Sprintf("You are about to delete service account %q. Software that uses it will lose access.", id)); err != nil {
				return err
			}
		}
		ctx := cmd.Context()
		cl, err := accounts.NewResourceManagerV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		req := &rmpb.DeleteServiceAccountRequest{Name: name}
		debugPrint(cmd, req)
		op, err := cl.DeleteServiceAccount(ctx, req)
		if err != nil {
			return fmt.Errorf("failed to delete service account: %w", err)
		}
		debugPrint(cmd, op)
		op, err = accounts.WaitForOperation(ctx, cl.GetOperation, op, deleteOpTimeout)
		if err != nil {
			return fmt.Errorf("failed to wait for operation: %w", err)
		}
		debugPrint(cmd, op)
		if op.GetError() != nil {
			return fmt.Errorf("failed to delete service account: %v", op.GetError())
		}
		fmt.Fprintf(cmd.OutOrStdout(), "Deleted service account %s.\n", id)
		return nil
	},
}

func init() {
	deleteCmd.Flags().StringVar(&flagID, "id", "", "The ID (sa-<id>) or resource name of the service account.")
	deleteCmd.Flags().BoolVar(&flagYes, "yes", false, "Skip the confirmation prompt.")
	deleteCmd.MarkFlagRequired("id")
	serviceAccountCmd.AddCommand(deleteCmd)
}

// confirm asks the user to type "yes" to confirm a destructive action. The
// prompt goes to stderr, so that it doesn't end up in redirected output.
func confirm(cmd *cobra.Command, prompt string) error {
	fmt.Fprintf(cmd.ErrOrStderr(), "%s\nType \"yes\" to continue: ", prompt)
	input, err := bufio.NewReader(cmd.InOrStdin()).ReadString('\n')
	if err != nil && input == "" {
		if errors.Is(err, io.EOF) {
			return fmt.Errorf("failed to read confirmation; pass --yes to skip it")
		}
		return fmt.Errorf("failed to read confirmation: %w", err)
	}
	if !strings.EqualFold(strings.TrimSpace(input), "yes") {
		return errors.New("aborted")
	}
	return nil
}
