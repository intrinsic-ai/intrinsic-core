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

// Package serviceaccount provides commands for managing the service accounts of
// an organization.
package serviceaccount

import (
	"fmt"
	"strings"

	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/cmd/serviceaccount/credential"
	"intrinsic/tools/inctl/util/accounts/accounts"
	"intrinsic/tools/inctl/util/cobrautil"
	"intrinsic/tools/inctl/util/orgutil"
	"intrinsic/tools/inctl/util/viperutil"

	"github.com/spf13/cobra"
	"github.com/spf13/viper"
	"google.golang.org/protobuf/proto"
)

const (
	orgPrefix            = "organizations/"
	serviceAccountsInfix = "/serviceAccounts/"
)

var vipr = viper.New()

// serviceAccountCmd is the `inctl service-account` command.
var serviceAccountCmd = cobrautil.ParentOfNestedSubcommands("service-account", "Manage the service accounts of your Flowstate organization.")

var (
	flagDebugRequests bool
	flagDisplayName   string
	flagCredential    string
	flagMetadata      string
	flagPublicKey     string
	flagID            string
)

func init() {
	serviceAccountCmd.Aliases = []string{"service-accounts"}
	serviceAccountCmd.Long = `Manage the service accounts of your Flowstate organization.

A service account is an identity for software that runs outside of an IPC
(e.g. on a server) and needs to call Flowstate APIs on behalf of the
organization. It authenticates with a private key that is stored in a
credential file and never leaves the machine that uses it.

Creating a service account takes two steps:

 1. On the machine that will use the service account, run
    'inctl service-account create-key'. This works offline and doesn't need
    you to log in. It writes a credential file with the private key, and a
    serviceaccount.json file with only public information.
 2. Copy serviceaccount.json to a machine where you are logged in to inctl,
    and run 'inctl service-account register' to create the service account.

Then grant it a role with 'inctl organization role-bindings grant'.`

	serviceAccountCmd.PersistentFlags().BoolVar(&flagDebugRequests, "debug-requests", false, "If true, print the full request and response for each API call.")
	_ = serviceAccountCmd.PersistentFlags().MarkHidden("debug-requests")
	serviceAccountCmd.PersistentFlags().String(orgutil.KeyOrganization, "", "The Intrinsic organization to use (can also be set via INTRINSIC_ORG env var).")
	serviceAccountCmd.PersistentFlags().String(orgutil.KeyEnvironment, "", "Auth environment to use (can also be set via INTRINSIC_ENV env var).")
	_ = serviceAccountCmd.PersistentFlags().MarkHidden(orgutil.KeyEnvironment)
	viperutil.BindFlags(vipr, serviceAccountCmd.PersistentFlags(), viperutil.BindToListEnv(orgutil.KeyOrganization, orgutil.KeyEnvironment))

	root.RootCmd.AddCommand(serviceAccountCmd)
}

// processOrgFlag returns the organization from the --org flag.
func processOrgFlag() (string, error) {
	org, err := processOptionalOrgFlag()
	if err != nil {
		return "", err
	}
	if org == "" {
		return "", fmt.Errorf("the --org flag is required for this command")
	}
	return org, nil
}

// processOptionalOrgFlag returns the organization from the --org flag, or ""
// if it isn't set.
func processOptionalOrgFlag() (string, error) {
	org := vipr.GetString(orgutil.KeyOrganization)
	// Service accounts are managed by the global accounts service, so like
	// `inctl organization`, these commands don't need a project.
	if strings.Contains(org, "@") {
		return "", fmt.Errorf("`--org=<org>@<project>` syntax is not supported and not required by `inctl service-account`")
	}
	return org, nil
}

// serviceAccountName returns the resource name of a service account. id can be
// the ID (sa-<id>) or the resource name of the service account.
func serviceAccountName(org, id string) (string, error) {
	prefix := orgPrefix + org + serviceAccountsInfix
	saID := id
	if strings.HasPrefix(saID, orgPrefix) {
		if !strings.HasPrefix(saID, prefix) {
			return "", fmt.Errorf("service account %q is not in organization %q", id, org)
		}
		saID = strings.TrimPrefix(saID, prefix)
	}
	if credential.ValidateID(saID) != nil {
		return "", fmt.Errorf("invalid service account %q, expected sa-<id> or its resource name", id)
	}
	return prefix + saID, nil
}

// lastSegment returns the last segment of a resource name, i.e. the ID.
func lastSegment(name string) string {
	return name[strings.LastIndex(name, "/")+1:]
}

// debugPrint prints a request or response to stderr if --debug-requests is
// set. It uses stderr so that it doesn't break --output=json.
func debugPrint(cmd *cobra.Command, p proto.Message) {
	if flagDebugRequests {
		accounts.PrintProto(cmd.ErrOrStderr(), p)
	}
}
