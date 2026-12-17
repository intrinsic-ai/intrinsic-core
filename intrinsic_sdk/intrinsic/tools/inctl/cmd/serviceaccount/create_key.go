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
	"os"

	"intrinsic/tools/inctl/cmd/serviceaccount/credential"
	"intrinsic/tools/inctl/util/accounts/accounts"
	"intrinsic/tools/inctl/util/orgutil"

	"github.com/spf13/cobra"
	"github.com/spf13/viper"
)

const privateKeyWarning = `
The credential file contains a private key. Treat it like a password: keep it
on this machine, readable only by the user that runs the software, and don't
commit it to source control. If it is leaked, delete the key with
'inctl service-account delete-key'.
`

var createKeyCmdHelp = `
Create a key for a service account, and write its credential and metadata
files. Run this on the machine that will use the service account. It works
offline and doesn't need you to log in to inctl.

By default, a new ECDSA P-384 key pair is generated, and the private key is
written to the credential file, which only the current user can read. The
private key never needs to leave this machine.

The metadata file (e.g. serviceaccount.json) contains only public information:
the service account ID, the environment and the public key. It is safe to
copy. Copy it to a machine where you are logged in to inctl, and run
'inctl service-account register' to create the service account in your
organization or add the key to it. The credential file can't be used until
then.

By default, a new service account ID is generated. To rotate the key of an
existing service account, pass its ID with --id, register the new key, update
the software to use the new credential file, then delete the old key with
'inctl service-account delete-key'.

If you already have a key pair, for example in an HSM, pass its PEM-encoded
public key with --public-key. The credential file then has no private key.

The environment comes from --env, and defaults to prod. The key can only be
registered in that environment.

Example:

		inctl service-account create-key --credential=credential.json --metadata=serviceaccount.json
`

var createKeyCmd = &cobra.Command{
	Use:   "create-key",
	Short: "Create a key for a service account, without contacting the server.",
	Long:  createKeyCmdHelp,
	Args:  cobra.NoArgs,
	RunE: func(cmd *cobra.Command, args []string) error {
		if f := cmd.Flags().Lookup(orgutil.KeyOrganization); f != nil && f.Changed {
			return fmt.Errorf("create-key doesn't take --org: the organization is chosen with 'inctl service-account register --org'")
		}
		// Only --env selects the environment, not the inctl login of an
		// organization. This only reads the local inctl configuration.
		envOnly := viper.New()
		envOnly.Set(orgutil.KeyEnvironment, vipr.GetString(orgutil.KeyEnvironment))
		domain, err := accounts.AccountsDomain(envOnly)
		if err != nil {
			return err
		}
		id := flagID
		if id == "" {
			if id, err = credential.NewID(); err != nil {
				return err
			}
		} else if err := credential.ValidateID(id); err != nil {
			return err
		}

		var pub, priv string
		if flagPublicKey != "" {
			if pub, err = credential.ReadPublicKey(flagPublicKey); err != nil {
				return err
			}
		} else {
			k, err := credential.GenerateKey()
			if err != nil {
				return fmt.Errorf("failed to generate key: %w", err)
			}
			if priv, err = credential.EncodePrivateKey(k); err != nil {
				return err
			}
			if pub, err = credential.EncodePublicKey(k.Public()); err != nil {
				return err
			}
		}

		// Write the credential file first, so that the metadata file (which
		// leads to the key being registered) only exists if the credential
		// file was written.
		if err := credential.Write(flagCredential, credential.New(domain, id, priv)); err != nil {
			return err
		}
		if err := credential.WriteMetadata(flagMetadata, credential.NewMetadata(domain, id, pub)); err != nil {
			os.Remove(flagCredential)
			return err
		}

		out := cmd.OutOrStdout()
		if priv == "" {
			fmt.Fprintf(out, "Wrote the credential file (without a private key) for a new key of service account %s to %s.\n", id, flagCredential)
		} else {
			fmt.Fprintf(out, "Wrote the credential file for a new key of service account %s to %s.\n", id, flagCredential)
		}
		fmt.Fprintf(out, `Wrote its metadata to %s.

The key can't be used until it is registered. Copy %s to a machine
where you are logged in to inctl, and run:

	inctl service-account register --metadata=%s
`, flagMetadata, flagMetadata, flagMetadata)
		if priv != "" {
			fmt.Fprint(out, privateKeyWarning)
		}
		return nil
	},
}

func init() {
	createKeyCmd.Flags().StringVar(&flagCredential, "credential", "", "The path to write the credential file to. Must not exist yet.")
	createKeyCmd.Flags().StringVar(&flagMetadata, "metadata", "", "The path to write the metadata file to (e.g. serviceaccount.json). Must not exist yet.")
	createKeyCmd.Flags().StringVar(&flagID, "id", "", "Optional ID (sa-<id>) of an existing service account to create a new key for, e.g. to rotate its key. By default, a new ID is generated.")
	createKeyCmd.Flags().StringVar(&flagPublicKey, "public-key", "", "Optional path to a PEM-encoded public key to use instead of generating a key pair.")
	createKeyCmd.MarkFlagRequired("credential")
	createKeyCmd.MarkFlagRequired("metadata")
	serviceAccountCmd.AddCommand(createKeyCmd)
}
