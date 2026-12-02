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

package identity

import (
	"errors"
	"strings"

	"github.com/google/go-containerregistry/pkg/authn"
)

// externalServiceAccountEmailSuffix is the email domain for service accounts
// that customer org admins create for their own software. Not to be confused
// with IntrinsicServiceAccountEmailSuffix, which is for Intrinsic's internal
// automation.
//
// This is only in the internal part of the package: clients get the email of
// a service account from the server rather than deriving it from the ID.
const externalServiceAccountEmailSuffix = "@serviceaccounts.intrinsic.equipment"

// IsExternalServiceAccount returns whether the email belongs to a service
// account that a customer org admin created.
func IsExternalServiceAccount(email string) bool {
	return strings.HasSuffix(email, externalServiceAccountEmailSuffix)
}

// ServiceAccountEmail returns the email of the service account with the given
// ID, which a customer org admin created.
// Example: "sa-9m4e2mr0ui3e8a215n4g" -> "sa-9m4e2mr0ui3e8a215n4g@serviceaccounts.intrinsic.equipment"
func ServiceAccountEmail(id string) string {
	return id + externalServiceAccountEmailSuffix
}

// ServiceAccountIDFromEmail returns the ID of the service account with the
// given email, and whether the email belongs to an external service account.
// It doesn't validate the format of the ID.
func ServiceAccountIDFromEmail(email string) (string, bool) {
	return strings.CutSuffix(email, externalServiceAccountEmailSuffix)
}

// RegistryAuthenticator returns a go-containerregistry authenticator that
// authenticates registry requests (e.g. to GAR Proxy) as the given user.
//
// The authenticator sends the user's JWT as a Bearer credential, so it must
// only be used with registries that are trusted to receive that token.
// Returns an error wrapping [ErrUnauthenticated] if u is nil or has no JWT.
func RegistryAuthenticator(u *User) (authn.Authenticator, error) {
	if u == nil || u.jwt == "" {
		return nil, errors.Join(ErrUnauthenticated, errNoJWT)
	}
	return &authn.Bearer{Token: u.jwt}, nil
}
