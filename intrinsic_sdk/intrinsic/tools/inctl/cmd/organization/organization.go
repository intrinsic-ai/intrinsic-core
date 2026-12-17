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

// Package organization provides commands for viewing and managing your organizations.
package organization

import (
	"fmt"
	"io"
	"os"
	"slices"
	"strings"

	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/util/accounts/accounts"
	"intrinsic/tools/inctl/util/cobrautil"
	"intrinsic/tools/inctl/util/orgutil"
	"intrinsic/tools/inctl/util/viperutil"

	"github.com/spf13/viper"
	"google.golang.org/protobuf/proto"
)

var (
	vipr               = viper.New()
	protoOut io.Writer = os.Stdout
)

// organizationCmd is the `inctl organization` command.
var organizationCmd = cobrautil.ParentOfNestedSubcommands("organization", "Manage your Flowstate organizations.")

var (
	flagDebugRequests   bool
	flagName            string
	flagEmail           string
	flagInvitationName  string
	flagInvitationToken string
	flagJoinToken       string
	flagRoleCSV         string
	flagRole            string
	flagParent          string
	flagShowDeleted     bool
	flagOrgDisplayName  string
	flagYes             bool
)

func init() {
	organizationCmd.Aliases = []string{"organizations"}
	connectInit()
	root.RootCmd.AddCommand(organizationCmd)
}

func connectInit() {
	organizationCmd.PersistentFlags().BoolVar(&flagDebugRequests, "debug-requests", false, "If true, print the full request and response for each API call.")
	_ = organizationCmd.PersistentFlags().MarkHidden("debug-requests")

	// Register --org and --env flags.
	// We are not using orgutil.Wrap here because that enforced org->project validation
	// which we do not require here.
	organizationCmd.PersistentFlags().String(orgutil.KeyOrganization, "", "The Intrinsic organization to use (can also be set via INTRINSIC_ORG env var).")
	organizationCmd.PersistentFlags().String(orgutil.KeyEnvironment, "", "Auth environment to use (can also be set via INTRINSIC_ENV env var).")
	_ = organizationCmd.PersistentFlags().MarkHidden(orgutil.KeyEnvironment)
	// Bind --org and --env flags to INTRINSIC_ORG and INTRINSIC_ENV environment variables.
	viperutil.BindFlags(vipr, organizationCmd.PersistentFlags(), viperutil.BindToListEnv(orgutil.KeyOrganization, orgutil.KeyEnvironment))
}

const (
	orgPrefix = "organizations/"
)

func addPrefix(s string, prefix string) string {
	if strings.HasPrefix(s, prefix) {
		return s
	}
	return prefix + s
}

func addPrefixes(s []string, prefix string) []string {
	ps := slices.Clone(s)
	for i := range ps {
		ps[i] = addPrefix(ps[i], prefix)
	}
	return ps
}

// checkOrgNotIntrinsic makes sure the organization is not a reserved name.
func checkOrgNotIntrinsic() error {
	if vipr.GetString(orgutil.KeyOrganization) == "intrinsic" {
		return fmt.Errorf("the current organization cannot be 'intrinsic' for this command")
	}
	return nil
}

// processOrgFlag parses the org flag. Errors if the organization is not given.
func processOrgFlag() (string, error) {
	org := vipr.GetString(orgutil.KeyOrganization)
	if org == "" {
		return "", fmt.Errorf("the --org flag is required for this command")
	}
	if err := checkOrgNotIntrinsic(); err != nil {
		return "", err
	}
	// The `inctl organization` command does not support @project.
	// This is to avoid confusion with the `--env` flag and enforce
	// the notion that `inctl organization` is a global command.
	if strings.Contains(org, "@") {
		return "", fmt.Errorf("`--org=<org>@<project>` syntax is not supported and not required by `inctl organization`")
	}
	return org, nil
}

// resolveOrgArgOrFlag resolves the organization from an optional positional argument or falls back to --org / Viper config.
func resolveOrgArgOrFlag(args []string) (string, error) {
	if len(args) > 0 && args[0] != "" {
		org := args[0]
		if strings.Contains(org, "@") {
			return "", fmt.Errorf("`<org>@<project>` syntax is not supported and not required by `inctl organization`")
		}
		return org, nil
	}
	return processOrgFlag()
}

func protoPrint(p proto.Message) {
	accounts.PrintProto(protoOut, p)
}
