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
	"strings"
	"time"

	"intrinsic/tools/inctl/cmd/serviceaccount/credential"
	"intrinsic/tools/inctl/util/accounts/accounts"

	"github.com/spf13/cobra"

	rmpb "intrinsic/kubernetes/accounts/service/api/resourcemanager/v1/resourcemanager_go_proto"
)

const keysInfix = "/keys/"

var flagKeyID string

var deleteKeyCmdHelp = `
Delete a key of a service account.

Identify the key either with --id and --key-id, or with the metadata file that
was used to register it (e.g. serviceaccount.json). With a metadata file, the
key is found by comparing its public key with the keys of the service account.
'inctl service-account list' shows the ID, creation date and last use of each
key.

The credential file isn't needed: don't copy it off the machine that uses the
key, as it contains the private key.

Software that uses the key will no longer be able to get tokens. Deleting the
last key is allowed: the service account then can't get tokens until a key is
registered.

Examples:

		inctl service-account delete-key --org=exampleorg --id=sa-9m4e2mr0ui3e8a215n4g --key-id=0b1c...
		inctl service-account delete-key --org=exampleorg --metadata=serviceaccount-old.json
`

var deleteKeyCmd = &cobra.Command{
	Use:   "delete-key",
	Short: "Delete a key of a service account.",
	Long:  deleteKeyCmdHelp,
	Args:  cobra.NoArgs,
	RunE: func(cmd *cobra.Command, args []string) error {
		org, saName, keyID, m, err := keyToDelete()
		if err != nil {
			return err
		}
		if m != nil {
			if err := checkEnvironment(m); err != nil {
				return err
			}
		}
		saID := lastSegment(saName)
		ctx := cmd.Context()
		cl, err := accounts.NewResourceManagerV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		keyDesc := fmt.Sprintf("%q", keyID)
		if m != nil {
			key, err := findKey(cmd, cl, org, saName, m)
			if err != nil {
				return err
			}
			keyID = key.GetKeyId()
			keyDesc = fmt.Sprintf("%q", keyID)
			if key.GetCreateTime() != nil {
				keyDesc += fmt.Sprintf(" (created %s)", key.GetCreateTime().AsTime().Format(time.DateOnly))
			}
		}
		if !flagYes {
			// TODO: rodrigoq - add GetServiceAccount and use to add display name to prompt
			if err := confirm(cmd, fmt.Sprintf("You are about to delete key %s of service account %q. Software that uses the key will lose access.", keyDesc, saID)); err != nil {
				return err
			}
		}
		req := &rmpb.DeleteServiceAccountKeyRequest{Name: saName + keysInfix + keyID}
		debugPrint(cmd, req)
		if _, err := cl.DeleteServiceAccountKey(ctx, req); err != nil {
			return fmt.Errorf("failed to delete key: %w", err)
		}
		fmt.Fprintf(cmd.OutOrStdout(), "Deleted key %s of service account %s.\n", keyID, saID)
		return nil
	},
}

// keyToDelete returns the organization, the resource name of the service
// account and the ID of the key to delete, either from --org and --metadata or
// from --org, --id and --key-id. If --metadata is used, it returns the
// metadata instead of a key ID, and the caller must find the key with findKey.
func keyToDelete() (org, saName, keyID string, m *credential.Metadata, err error) {
	if flagMetadata != "" {
		if flagID != "" || flagKeyID != "" {
			return "", "", "", nil, fmt.Errorf("--metadata can't be combined with --id or --key-id")
		}
	} else {
		if flagID == "" || flagKeyID == "" {
			return "", "", "", nil, fmt.Errorf("either --metadata or both --id and --key-id are required")
		}
		if strings.Contains(flagKeyID, "/") {
			return "", "", "", nil, fmt.Errorf("invalid --key-id %q", flagKeyID)
		}
	}
	org, err = processOrgFlag()
	if err != nil {
		return "", "", "", nil, err
	}
	if flagMetadata == "" {
		saName, err = serviceAccountName(org, flagID)
		if err != nil {
			return "", "", "", nil, err
		}
		return org, saName, flagKeyID, nil, nil
	}
	m, err = credential.LoadMetadata(flagMetadata)
	if err != nil {
		return "", "", "", nil, fmt.Errorf("%w\nYou can also delete the key with --org, --id and --key-id", err)
	}
	saName, err = serviceAccountName(org, m.ClientID)
	if err != nil {
		return "", "", "", nil, err
	}
	return org, saName, "", m, nil
}

// findKey returns the key of a service account in org whose public key
// matches the public key in a metadata file.
func findKey(cmd *cobra.Command, cl accounts.ResourceManagerV1Client, org, saName string, m *credential.Metadata) (*rmpb.ServiceAccountKey, error) {
	pub, err := credential.ParsePublicKey(m.PublicKey)
	if err != nil {
		return nil, err
	}
	sas, err := listServiceAccounts(cmd, cl, org)
	if err != nil {
		return nil, err
	}
	for _, sa := range sas {
		if sa.GetName() != saName {
			continue
		}
		for _, k := range sa.GetKeys() {
			// Skip keys that can't be parsed, since they can't match.
			if ok, err := credential.PublicKeyMatches(pub, k.GetPublicKey()); err == nil && ok {
				return k, nil
			}
		}
		return nil, fmt.Errorf("the key in metadata file %s is not a key of service account %s; it may have been deleted already", flagMetadata, m.ClientID)
	}
	return nil, fmt.Errorf("service account %s not found in organization %q", m.ClientID, org)
}

// checkEnvironment checks that the client will connect to the accounts service
// that the metadata file is for.
func checkEnvironment(m *credential.Metadata) error {
	domain, err := accounts.AccountsDomain(vipr)
	if err != nil {
		return err
	}
	if m.AccountsDomain() != domain {
		return fmt.Errorf("metadata file %s is for %s, but inctl would connect to %s; use --env to select the environment", flagMetadata, m.AccountsDomain(), domain)
	}
	return nil
}

func init() {
	deleteKeyCmd.Flags().StringVar(&flagID, "id", "", "The ID (sa-<id>) or resource name of the service account. Requires --key-id.")
	deleteKeyCmd.Flags().StringVar(&flagKeyID, "key-id", "", "The ID of the key to delete, as shown by 'inctl service-account list'. Requires --id.")
	deleteKeyCmd.Flags().StringVar(&flagMetadata, "metadata", "", "The metadata file of the key to delete (e.g. serviceaccount.json), instead of --id and --key-id.")
	deleteKeyCmd.Flags().BoolVar(&flagYes, "yes", false, "Skip the confirmation prompt.")
	serviceAccountCmd.AddCommand(deleteKeyCmd)
}
