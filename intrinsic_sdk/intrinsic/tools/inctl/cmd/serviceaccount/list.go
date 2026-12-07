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
	"bytes"
	"fmt"
	"strings"
	"text/tabwriter"
	"time"

	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/util/accounts/accounts"
	"intrinsic/tools/inctl/util/printer"

	"github.com/spf13/cobra"

	rmpb "intrinsic/kubernetes/accounts/service/api/resourcemanager/v1/resourcemanager_go_proto"

	tpb "google.golang.org/protobuf/types/known/timestamppb"
)

type printableServiceAccounts []*rmpb.ServiceAccount

// String prints one row per key, with the service account's columns only on
// its first row, so that each key ID can be passed to delete-key --key-id.
func (s printableServiceAccounts) String() string {
	b := new(bytes.Buffer)
	w := tabwriter.NewWriter(b,
		/*minwidth=*/ 1 /*tabwidth=*/, 1 /*padding=*/, 1 /*padchar=*/, ' ' /*flags=*/, 0)
	fmt.Fprintln(w, "ID\tDisplay name\tEmail\tCreated\tKey ID\tKey algorithm\tKey created\tKey last used")
	for _, sa := range s {
		saCols := fmt.Sprintf("%s\t%s\t%s\t%s", lastSegment(sa.GetName()), sa.GetDisplayName(), sa.GetEmail(), formatDate(sa.GetCreateTime()))
		if len(sa.GetKeys()) == 0 {
			fmt.Fprintf(w, "%s\t-\t-\t-\t-\n", saCols)
			continue
		}
		for _, k := range sa.GetKeys() {
			alg := k.GetAlgorithm()
			if alg == "" {
				alg = "-"
			}
			lastUsed := "never"
			if k.GetLastUsedTime() != nil {
				lastUsed = formatDate(k.GetLastUsedTime())
			}
			fmt.Fprintf(w, "%s\t%s\t%s\t%s\t%s\n", saCols, k.GetKeyId(), alg, formatDate(k.GetCreateTime()), lastUsed)
			saCols = "\t\t\t"
		}
	}
	w.Flush()
	return strings.TrimSuffix(b.String(), "\n")
}

// formatDate returns the date of t, or "" if t is unset.
func formatDate(t *tpb.Timestamp) string {
	if t == nil {
		return ""
	}
	return t.AsTime().Format(time.DateOnly)
}

func (s printableServiceAccounts) MarshalJSON() ([]byte, error) {
	return accounts.MarshalProtoSlice(s)
}

var listCmdHelp = `
List the service accounts of an organization and their keys.

Each key is shown on its own row, with its key ID, algorithm, when it was
created and when it was last used to get a token (updated at most once per
hour). Use the key ID with 'inctl service-account delete-key --key-id'.

Example:

		inctl service-account list --org=exampleorg
`

var listCmd = &cobra.Command{
	Use:   "list",
	Short: "List the service accounts of an organization.",
	Long:  listCmdHelp,
	Args:  cobra.NoArgs,
	RunE: func(cmd *cobra.Command, args []string) error {
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewResourceManagerV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		sas, err := listServiceAccounts(cmd, cl, org)
		if err != nil {
			return err
		}
		prtr, err := printer.NewPrinterWithWriter(root.FlagOutput, cmd.OutOrStdout())
		if err != nil {
			return err
		}
		prtr.Print(printableServiceAccounts(sas))
		return nil
	},
}

// listServiceAccounts returns all service accounts of an organization.
func listServiceAccounts(cmd *cobra.Command, cl accounts.ResourceManagerV1Client, org string) ([]*rmpb.ServiceAccount, error) {
	var sas []*rmpb.ServiceAccount
	pageToken := ""
	for {
		req := &rmpb.ListServiceAccountsRequest{Parent: orgPrefix + org, PageToken: pageToken}
		debugPrint(cmd, req)
		resp, err := cl.ListServiceAccounts(cmd.Context(), req)
		if err != nil {
			return nil, fmt.Errorf("failed to list service accounts: %w", err)
		}
		debugPrint(cmd, resp)
		sas = append(sas, resp.GetServiceAccounts()...)
		pageToken = resp.GetNextPageToken()
		if pageToken == "" {
			return sas, nil
		}
	}
}

func init() {
	serviceAccountCmd.AddCommand(listCmd)
}
