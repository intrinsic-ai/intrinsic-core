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

	"intrinsic/tools/inctl/cmd/serviceaccount/credential"
	"intrinsic/tools/inctl/util/accounts/accounts"

	"github.com/spf13/cobra"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	rmpb "intrinsic/kubernetes/accounts/service/api/resourcemanager/v1/resourcemanager_go_proto"
)

var registerCmdHelp = `
Register a key that was created with 'inctl service-account create-key'.

This reads the metadata file written by create-key (e.g. serviceaccount.json),
which is safe to copy from the machine that will use the service account. If
the service account doesn't exist yet, it is created in the organization given
by --org, with --display-name if given. Then the key is added to it. Running
register again with the same metadata file has no further effect.

To change the display name of an existing service account, use
'inctl service-account rename'.

A new service account has no access. Grant it a role on the organization with
'inctl organization role-bindings grant'.

Example:

		inctl service-account register --org=exampleorg --metadata=serviceaccount.json --display-name="Line 1 server"
`

var registerCmd = &cobra.Command{
	Use:   "register",
	Short: "Create a service account or add a key to it, from a metadata file.",
	Long:  registerCmdHelp,
	Args:  cobra.NoArgs,
	RunE: func(cmd *cobra.Command, args []string) error {
		m, err := credential.LoadMetadata(flagMetadata)
		if err != nil {
			return err
		}
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		domain, err := accounts.AccountsDomain(vipr)
		if err != nil {
			return err
		}
		if domain != m.AccountsDomain() {
			return fmt.Errorf("metadata file %s is for %s, but inctl would connect to %s; use --env to select the environment", flagMetadata, m.AccountsDomain(), domain)
		}

		ctx := cmd.Context()
		cl, err := accounts.NewResourceManagerV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		saName := orgPrefix + org + serviceAccountsInfix + m.ClientID
		req := &rmpb.CreateServiceAccountRequest{
			Parent:           orgPrefix + org,
			ServiceAccountId: m.ClientID,
			ServiceAccount: &rmpb.ServiceAccount{
				DisplayName: flagDisplayName,
			},
		}
		debugPrint(cmd, req)
		sa, err := cl.CreateServiceAccount(ctx, req)
		created := err == nil
		switch {
		case created:
			debugPrint(cmd, sa)
		case status.Code(err) == codes.AlreadyExists:
			// The service account exists, e.g. because this is a new key for
			// it or because register is run again. Look it up for its email,
			// which also checks that it's in this organization.
			if sa, err = findServiceAccount(cmd, cl, org, saName); err != nil {
				return err
			}
			if flagDisplayName != "" {
				fmt.Fprintf(cmd.ErrOrStderr(), "Service account %s already exists, so --display-name is ignored. To change its display name, run 'inctl service-account rename'.\n", m.ClientID)
			}
		default:
			return fmt.Errorf("failed to register service account %s: %w", m.ClientID, err)
		}
		email := sa.GetEmail()

		// Add the key. ALREADY_EXISTS means the service account already has
		// this key, e.g. because register is run again.
		keyReq := &rmpb.CreateServiceAccountKeyRequest{
			Parent: saName,
			Key:    &rmpb.ServiceAccountKey{PublicKey: m.PublicKey},
		}
		debugPrint(cmd, keyReq)
		key, err := cl.CreateServiceAccountKey(ctx, keyReq)
		alreadyRegistered := status.Code(err) == codes.AlreadyExists
		switch {
		case err == nil:
			debugPrint(cmd, key)
		case alreadyRegistered:
		case created:
			return fmt.Errorf("created service account %s, but adding the key to it failed: %w\nRun register again to retry", m.ClientID, err)
		default:
			return fmt.Errorf("failed to add the key to service account %s: %w", m.ClientID, err)
		}

		accessHint := "The service account has no access yet. To let it use the clusters of the\norganization, run:"
		switch {
		case created && !alreadyRegistered:
			fmt.Fprintf(cmd.OutOrStdout(), "Created service account %s (%s) in organization %s with key %s.\n", m.ClientID, email, org, key.GetKeyId())
		case created:
			fmt.Fprintf(cmd.OutOrStdout(), "Created service account %s (%s) in organization %s, which already has the key.\n", m.ClientID, email, org)
		case alreadyRegistered:
			fmt.Fprintf(cmd.OutOrStdout(), "The key is already registered to service account %s (%s) in organization %s.\n", m.ClientID, email, org)
			accessHint = "If the service account has no access yet, run this to let it use the clusters\nof the organization:"
		default:
			fmt.Fprintf(cmd.OutOrStdout(), "Added key %s to the existing service account %s (%s) in organization %s.\n", key.GetKeyId(), m.ClientID, email, org)
			accessHint = "If the service account has no access yet, run this to let it use the clusters\nof the organization:"
		}

		fmt.Fprintf(cmd.OutOrStdout(), `
%s

	inctl organization role-bindings grant --org=%s --role=clusterUser --email=%s
`, accessHint, org, email)
		return nil
	},
}

// findServiceAccount returns the service account with the given resource name
// in org. It returns an error if org has no such service account, e.g.
// because its ID belongs to another organization or to a deleted service
// account.
func findServiceAccount(cmd *cobra.Command, cl accounts.ResourceManagerV1Client, org, saName string) (*rmpb.ServiceAccount, error) {
	sas, err := listServiceAccounts(cmd, cl, org)
	if err != nil {
		return nil, err
	}
	for _, sa := range sas {
		if sa.GetName() == saName {
			return sa, nil
		}
	}
	return nil, fmt.Errorf(`service account %s already exists, but not in organization %q
If the ID belongs to another organization or to a deleted service account, run
'inctl service-account create-key' again without --id to get a new ID`, lastSegment(saName), org)
}

func init() {
	registerCmd.Flags().StringVar(&flagMetadata, "metadata", "", "The path to the metadata file written by create-key (e.g. serviceaccount.json).")
	registerCmd.MarkFlagRequired("metadata")
	registerCmd.Flags().StringVar(&flagDisplayName, "display-name", "", "Optional display name for a new service account. Defaults to the ID. Ignored if the service account already exists.")
	serviceAccountCmd.AddCommand(registerCmd)
}
