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

package organization

import (
	"bytes"
	"context"
	"fmt"
	"slices"
	"strings"
	"text/tabwriter"

	"intrinsic/tools/inctl/cmd/root"
	"intrinsic/tools/inctl/util/accounts/accounts"
	"intrinsic/tools/inctl/util/agents"
	"intrinsic/tools/inctl/util/cobrautil"
	"intrinsic/tools/inctl/util/printer"

	"github.com/spf13/cobra"

	pb "intrinsic/kubernetes/accounts/service/api/accesscontrol/v1/accesscontrol_go_proto"
)

var invitationsCmd = cobrautil.ParentOfNestedSubcommands("invitations", "Manage organization invitations.")

func invitationsInit(rootCmd *cobra.Command) {
	invitationsCmd.Aliases = []string{"invitation"}

	createInvitationCmd.Flags().StringVar(&flagEmail, "email", "", "The email address of the user to invite.")
	createInvitationCmd.Flags().StringVar(&flagRoleCSV, "roles", "", "Optional comma-separated list of roles to assign to the user when they accept the invitation.")
	createInvitationCmd.MarkFlagRequired("email")
	invitationsCmd.AddCommand(createInvitationCmd)

	invitationsCmd.AddCommand(listInvitationsCmd)

	registerInvitationNameFlags(getInvitationCmd, "get")
	invitationsCmd.AddCommand(getInvitationCmd)

	registerInvitationNameFlags(withdrawInvitation, "withdraw")
	invitationsCmd.AddCommand(withdrawInvitation)

	registerInvitationNameFlags(resendInvitation, "resend")
	invitationsCmd.AddCommand(resendInvitation)

	rootCmd.AddCommand(invitationsCmd)
}

func registerInvitationNameFlags(cmd *cobra.Command, verb string) {
	cmd.Flags().StringVar(&flagInvitationName, "name", "", fmt.Sprintf("The name of the invitation to %s.", verb))
	cmd.Flags().StringVar(&flagInvitationToken, "token", "", fmt.Sprintf("The token of the invitation to %s.", verb))
	_ = cmd.Flags().MarkDeprecated("token", "use --name instead")
	_ = cmd.Flags().MarkHidden("token")
}

var createInvitationHelp = `
Create an invitation for a user to join an organization by email address.

Use the --roles flag (comma-separated list) to assign roles to the user after they accept the invitation.

Example:

		inctl organization invitations create --email=user@example.com --org=exampleorg --roles=owner
`

var createInvitationCmd = &cobra.Command{
	Use:   "create",
	Short: "Create an invitation for a user to join an organization by email address.",
	Long:  createInvitationHelp,
	RunE:  runCreateInvitation,
}

func runCreateInvitation(cmd *cobra.Command, args []string) error {
	if err := agents.Check(cmd); err != nil {
		return err
	}
	org, err := processOrgFlag()
	if err != nil {
		return err
	}
	ctx := cmd.Context()
	cl, err := accounts.NewAccessControlV1Client(ctx, vipr)
	if err != nil {
		return err
	}
	req := pb.CreateOrganizationInvitationRequest{
		Parent: addPrefix(org, "organizations/"),
		Invitation: &pb.OrganizationInvitation{
			Organization: org,
			Email:        flagEmail,
			Roles:        addPrefixes(parseCSV(flagRoleCSV), "roles/"),
		},
	}
	if flagDebugRequests {
		protoPrint(&req)
	}
	op, err := cl.CreateOrganizationInvitation(ctx, &req)
	if err != nil {
		return fmt.Errorf("failed to create organization invitation: %w", err)
	}
	if flagDebugRequests {
		protoPrint(op)
	}
	return nil
}

var listInvitationsHelp = `
List pending user invitations of an organization.

Example:

		inctl organization invitations list --org=exampleorg
`

var listInvitationsCmd = &cobra.Command{
	Use:   "list",
	Short: "List pending invitations of an organization.",
	Long:  listInvitationsHelp,
	RunE: func(cmd *cobra.Command, args []string) error {
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewAccessControlV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		ois, err := listInvitations(ctx, cl, org)
		if err != nil {
			return err
		}
		prtr, err := printer.NewPrinter(root.FlagOutput)
		if err != nil {
			return err
		}
		prtr.Print(&invitationsList{is: ois})
		return nil
	},
}

type invitationsList struct {
	is []*pb.OrganizationInvitation
}

func (il *invitationsList) String() string {
	b := new(bytes.Buffer)
	w := tabwriter.NewWriter(b,
		/*minwidth=*/ 1 /*tabwidth=*/, 1 /*padding=*/, 1 /*padchar=*/, ' ' /*flags=*/, 0)
	fmt.Fprintf(w, "%s\t%s\t%s\t%s\n", "Email", "Roles", "Status", "Name")
	slices.SortFunc(il.is, func(a, b *pb.OrganizationInvitation) int {
		return strings.Compare(a.GetEmail(), b.GetEmail())
	})
	for _, o := range il.is {
		fmt.Fprintf(w, "%s\t%s\t%s\t%s\n", o.GetEmail(), formatRoles(o.GetRoles()), o.GetState(), extractInvitationName(o.GetName()))
	}
	w.Flush()
	return strings.TrimSuffix(b.String(), "\n")
}

func (il *invitationsList) MarshalJSON() ([]byte, error) {
	return accounts.MarshalProtoSlice(il.is)
}

func listInvitations(ctx context.Context, cl accounts.AccessControlV1Client, org string) ([]*pb.OrganizationInvitation, error) {
	req := pb.ListOrganizationInvitationsRequest{
		Parent: addPrefix(org, "organizations/"),
	}
	if flagDebugRequests {
		protoPrint(&req)
	}
	op, err := cl.ListOrganizationInvitations(ctx, &req)
	if err != nil {
		return nil, fmt.Errorf("failed to list organization invitations: %w", err)
	}
	if flagDebugRequests {
		protoPrint(op)
	}
	return op.GetInvitations(), nil
}

var withdrawInvitationHelp = `
Withdraw an invitation sent to an email address. This command marks an invitation as cancelled
making it no longer available to the user.

Examples:

		inctl organization invitations withdraw --org=exampleorg --name=24d7ab1f-8c55-4903-9352-4ce421bef264
		inctl organization invitations withdraw 24d7ab1f-8c55-4903-9352-4ce421bef264 --org=exampleorg
`

var withdrawInvitation = &cobra.Command{
	Use:   "withdraw [name]",
	Short: "Withdraw an invitation",
	Long:  withdrawInvitationHelp,
	Args:  cobra.MaximumNArgs(1),
	RunE: func(cmd *cobra.Command, args []string) error {
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		invName, err := resolveInvitationNameArgOrFlag(args)
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewAccessControlV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		name := addPrefix(org, "organizations/") + "/" + addPrefix(invName, "invitations/")
		req := pb.CancelOrganizationInvitationRequest{
			Name: name,
		}
		if flagDebugRequests {
			protoPrint(&req)
		}
		_, err = cl.CancelOrganizationInvitation(ctx, &req)
		if err != nil {
			return err
		}
		prtr, err := printer.NewPrinter(root.FlagOutput)
		if err != nil {
			return err
		}
		prtr.PrintSf("Invitation %s was successfully withdrawn.", name)
		return nil
	},
}

var resendInvitationHelp = `
Resend an existing invitation to an email address.

Examples:

		inctl organization invitations resend --org=exampleorg --name=24d7ab1f-8c55-4903-9352-4ce421bef264
		inctl organization invitations resend 24d7ab1f-8c55-4903-9352-4ce421bef264 --org=exampleorg
`

var resendInvitation = &cobra.Command{
	Use:   "resend [name]",
	Short: "Resend an invitation",
	Long:  resendInvitationHelp,
	Args:  cobra.MaximumNArgs(1),
	RunE: func(cmd *cobra.Command, args []string) error {
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		invName, err := resolveInvitationNameArgOrFlag(args)
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewAccessControlV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		name := addPrefix(org, "organizations/") + "/" + addPrefix(invName, "invitations/")
		req := pb.ResendOrganizationInvitationRequest{
			Name: name,
		}
		if flagDebugRequests {
			protoPrint(&req)
		}
		_, err = cl.ResendOrganizationInvitation(ctx, &req)
		if err != nil {
			return err
		}
		prtr, err := printer.NewPrinter(root.FlagOutput)
		if err != nil {
			return err
		}
		prtr.PrintSf("Invitation %s was successfully resent.", name)
		return nil
	},
}

func extractInvitationName(name string) string {
	parts := strings.Split(name, "/")
	return parts[len(parts)-1]
}

var getInvitationHelp = `
Get details of a pending user invitation by name.

Examples:

		inctl organization invitations get 24d7ab1f-8c55-4903-9352-4ce421bef264 --org=exampleorg
		inctl organization invitations get --name=24d7ab1f-8c55-4903-9352-4ce421bef264 --org=exampleorg
`

var getInvitationCmd = &cobra.Command{
	Use:   "get [name]",
	Short: "Get details of a pending invitation.",
	Long:  getInvitationHelp,
	Args:  cobra.MaximumNArgs(1),
	RunE: func(cmd *cobra.Command, args []string) error {
		invName, err := resolveInvitationNameArgOrFlag(args)
		if err != nil {
			return err
		}
		org, err := processOrgFlag()
		if err != nil {
			return err
		}
		ctx := cmd.Context()
		cl, err := accounts.NewAccessControlV1Client(ctx, vipr)
		if err != nil {
			return err
		}
		// Use list here as accesscontrol service does not implement a get method yet
		invs, err := listInvitations(ctx, cl, org)
		if err != nil {
			return err
		}
		want := strings.TrimPrefix(invName, "invitations/")
		for _, inv := range invs {
			if extractInvitationName(inv.GetName()) == want {
				protoPrint(inv)
				return nil
			}
		}
		return fmt.Errorf("invitation %q not found", invName)
	},
}

func resolveInvitationNameArgOrFlag(args []string) (string, error) {
	var argVal string
	if len(args) > 0 {
		argVal = args[0]
	}
	if flagInvitationName != "" && flagInvitationToken != "" {
		return "", fmt.Errorf("cannot specify both --name and --token")
	}
	flagVal := flagInvitationName
	if flagVal == "" {
		flagVal = flagInvitationToken
	}
	if argVal != "" && flagVal != "" {
		return "", fmt.Errorf("cannot specify invitation name both as a positional argument and via flag")
	}
	if argVal != "" {
		return argVal, nil
	}
	if flagVal != "" {
		return flagVal, nil
	}
	return "", fmt.Errorf("invitation name is required via positional argument or --name flag")
}
