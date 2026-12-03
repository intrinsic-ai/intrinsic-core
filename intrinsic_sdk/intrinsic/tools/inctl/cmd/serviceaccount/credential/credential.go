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

// Package credential generates service account IDs and keys, and reads and
// writes service account credential and metadata files.
//
// A credential file is a JSON file that contains everything a client needs to
// get a token for a service account: the service account ID, the token
// endpoint, the audience of the client assertion and the private key. The
// field names follow GCP service account key files where possible, so that
// users can map them to their auth libraries.
//
// A metadata file contains the public parts of a credential file: the service
// account ID, the environment and the public key. It is written next to the
// credential file on the machine that uses the key, and copied to an admin's
// machine to register the key with the server, so that the private key never
// has to leave the machine that uses it.
package credential

import (
	"crypto"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/x509"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"net/url"
	"os"
	"regexp"
	"runtime"
	"strings"
)

// fileType is the value of the "type" field of a credential file.
const fileType = "intrinsic_service_account"

// metadataType is the value of the "type" field of a metadata file.
const metadataType = "intrinsic_service_account_metadata"

// tokenPath is the path of the token endpoint on the accounts domain.
const tokenPath = "/oauth2/v1/token"

// idAlphabet is the lowercase base32hex alphabet, which service account IDs
// use after the "sa-" prefix.
const idAlphabet = "0123456789abcdefghijklmnopqrstuv"

// idLength is the number of random characters in a service account ID.
const idLength = 20

// clientIDRegexp matches service account IDs, which are "sa-" followed by 20
// characters from idAlphabet.
var clientIDRegexp = regexp.MustCompile(`^sa-[0-9a-v]{20}$`)

// NewID returns a new random service account ID, e.g.
// "sa-9m4e2mr0ui3e8a215n4g". It uses crypto/rand rather than an xid, which
// would leak the time, a hash of the hostname and the PID of the machine that
// created it.
func NewID() (string, error) {
	b := make([]byte, idLength)
	if _, err := rand.Read(b); err != nil {
		return "", fmt.Errorf("failed to generate service account ID: %w", err)
	}
	id := make([]byte, idLength)
	for i, c := range b {
		// len(idAlphabet) divides 256, so this is uniform.
		id[i] = idAlphabet[int(c)%len(idAlphabet)]
	}
	return "sa-" + string(id), nil
}

// ValidateID returns an error if id is not a valid service account ID.
func ValidateID(id string) error {
	if !clientIDRegexp.MatchString(id) {
		return fmt.Errorf("invalid service account ID %q, want sa- followed by 20 characters from [0-9a-v]", id)
	}
	return nil
}

// account identifies a service account and the environment it belongs to. It
// is embedded in both Credential and Metadata, so its JSON fields are
// promoted into both files.
type account struct {
	// ClientID is the ID of the service account, e.g.
	// "sa-9m4e2mr0ui3e8a215n4g".
	ClientID string `json:"client_id"`
	// Audience is the "aud" claim of the client assertion, e.g.
	// "https://accounts.intrinsic.ai". This is the issuer identifier of the
	// accounts service, not the token endpoint URL, and identifies the
	// environment that the service account belongs to.
	Audience string `json:"audience"`
}

func newAccount(accountsDomain, clientID string) account {
	return account{ClientID: clientID, Audience: "https://" + accountsDomain}
}

// AccountsDomain returns the domain of the accounts service that the service
// account belongs to, e.g. "accounts.intrinsic.ai".
func (a account) AccountsDomain() string {
	return strings.TrimPrefix(a.Audience, "https://")
}

func (a account) validate() error {
	for _, field := range []struct{ name, value string }{
		{"client_id", a.ClientID},
		{"audience", a.Audience},
	} {
		if field.value == "" {
			return fmt.Errorf("missing %q", field.name)
		}
	}
	if err := ValidateID(a.ClientID); err != nil {
		return err
	}
	audience, err := parseHTTPSURL("audience", a.Audience)
	if err != nil {
		return err
	}
	// Require the canonical form, so that AccountsDomain is just the host.
	// This rejects e.g. an uppercase scheme or host, a path, a query or a
	// fragment.
	if a.Audience != "https://"+strings.ToLower(audience.Host) {
		return fmt.Errorf("invalid audience %q, want https://<domain>", a.Audience)
	}
	return nil
}

// Credential is the content of a credential file.
type Credential struct {
	// Type is always "intrinsic_service_account".
	Type string `json:"type"`
	account
	// TokenURI is the URL of the token endpoint, e.g.
	// "https://accounts.intrinsic.ai/oauth2/v1/token".
	TokenURI string `json:"token_uri"`
	// PrivateKey is the PEM-encoded PKCS #8 private key. It is empty if the
	// private key is kept elsewhere (e.g. in an HSM).
	PrivateKey string `json:"private_key,omitempty"`
}

// String returns a description of the credential without the private key, so
// that printing a Credential doesn't leak the key into logs.
func (c Credential) String() string {
	// c is a copy (value receiver), so redacting it doesn't change the
	// caller's Credential.
	if c.PrivateKey != "" {
		c.PrivateKey = "<redacted>"
	}
	// plain has the same fields but no String method, so %+v doesn't recurse.
	type plain Credential
	return fmt.Sprintf("%+v", plain(c))
}

// GoString is like String, so that %#v doesn't print the private key either.
func (c Credential) GoString() string {
	return c.String()
}

// New returns a credential for a key of a service account. accountsDomain is
// the domain of the accounts service (e.g. "accounts.intrinsic.ai").
// privateKeyPEM may be empty if the private key is kept elsewhere.
//
// The credential doesn't name the key: JWTs signed with it don't need a "kid"
// header, because the server tries each key of the service account.
func New(accountsDomain, clientID, privateKeyPEM string) *Credential {
	a := newAccount(accountsDomain, clientID)
	return &Credential{
		Type:       fileType,
		account:    a,
		TokenURI:   a.Audience + tokenPath,
		PrivateKey: privateKeyPEM,
	}
}

// Metadata is the content of a metadata file, which describes a key of a
// service account without secrets. It is safe to copy to other machines.
type Metadata struct {
	// Type is always "intrinsic_service_account_metadata".
	Type string `json:"type"`
	account
	// PublicKey is the PEM-encoded PKIX public key.
	PublicKey string `json:"public_key"`
}

// NewMetadata returns the metadata for a key of a service account.
// accountsDomain is the domain of the accounts service (e.g.
// "accounts.intrinsic.ai").
func NewMetadata(accountsDomain, clientID, publicKeyPEM string) *Metadata {
	return &Metadata{
		Type:      metadataType,
		account:   newAccount(accountsDomain, clientID),
		PublicKey: publicKeyPEM,
	}
}

// WriteMetadata writes a metadata file. It refuses to overwrite an existing
// file, in case it belongs to another key.
func WriteMetadata(path string, m *Metadata) error {
	if err := m.validate(); err != nil {
		return err
	}
	b, err := json.MarshalIndent(m, "", "  ")
	if err != nil {
		return err
	}
	return writeNewFile(path, append(b, '\n'), 0644)
}

// LoadMetadata reads and validates a metadata file.
func LoadMetadata(path string) (*Metadata, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	m := &Metadata{}
	if err := json.Unmarshal(b, m); err != nil {
		return nil, fmt.Errorf("failed to parse metadata file %s: %w", path, err)
	}
	if err := m.validate(); err != nil {
		return nil, fmt.Errorf("metadata file %s: %w", path, err)
	}
	return m, nil
}

func (m *Metadata) validate() error {
	if m.Type != metadataType {
		return fmt.Errorf("type is %q, want %q", m.Type, metadataType)
	}
	if err := m.account.validate(); err != nil {
		return err
	}
	if m.PublicKey == "" {
		return fmt.Errorf("missing %q", "public_key")
	}
	if _, err := ParsePublicKey(m.PublicKey); err != nil {
		return err
	}
	return nil
}

// GenerateKey generates a new ECDSA P-256 key, which is used with ES256.
func GenerateKey() (*ecdsa.PrivateKey, error) {
	return ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
}

// EncodePrivateKey returns the PEM-encoded PKCS #8 form of a private key.
func EncodePrivateKey(key crypto.PrivateKey) (string, error) {
	der, err := x509.MarshalPKCS8PrivateKey(key)
	if err != nil {
		return "", fmt.Errorf("failed to marshal private key: %w", err)
	}
	return string(pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: der})), nil
}

// EncodePublicKey returns the PEM-encoded PKIX form of a public key, as
// expected by the ResourceManagerService.
func EncodePublicKey(key crypto.PublicKey) (string, error) {
	der, err := x509.MarshalPKIXPublicKey(key)
	if err != nil {
		return "", fmt.Errorf("failed to marshal public key: %w", err)
	}
	return string(pem.EncodeToMemory(&pem.Block{Type: "PUBLIC KEY", Bytes: der})), nil
}

// ParsePrivateKey parses a PEM-encoded PKCS #8 private key.
func ParsePrivateKey(privateKeyPEM string) (crypto.Signer, error) {
	block, _ := pem.Decode([]byte(privateKeyPEM))
	if block == nil || block.Type != "PRIVATE KEY" {
		return nil, errors.New("private key is not a PEM-encoded PKCS #8 key")
	}
	key, err := x509.ParsePKCS8PrivateKey(block.Bytes)
	if err != nil {
		return nil, fmt.Errorf("failed to parse private key: %w", err)
	}
	signer, ok := key.(crypto.Signer)
	if !ok {
		return nil, fmt.Errorf("unsupported private key type %T", key)
	}
	return signer, nil
}

// ReadPublicKey reads a PEM-encoded PKIX public key from a file, which must
// contain only that key. It only checks that the key can be parsed: the server
// decides which keys it accepts.
func ReadPublicKey(path string) (string, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return "", err
	}
	block, rest := pem.Decode(b)
	if block == nil || block.Type != "PUBLIC KEY" {
		return "", fmt.Errorf("%s does not contain a PEM-encoded public key", path)
	}
	if len(strings.TrimSpace(string(rest))) > 0 {
		return "", fmt.Errorf("%s contains more than a public key", path)
	}
	if _, err := x509.ParsePKIXPublicKey(block.Bytes); err != nil {
		return "", fmt.Errorf("failed to parse public key in %s: %w", path, err)
	}
	return string(pem.EncodeToMemory(block)), nil
}

// ParsePublicKey parses a PEM-encoded PKIX public key.
func ParsePublicKey(publicKeyPEM string) (crypto.PublicKey, error) {
	block, _ := pem.Decode([]byte(publicKeyPEM))
	if block == nil || block.Type != "PUBLIC KEY" {
		return nil, errors.New("public key is not a PEM-encoded PKIX key")
	}
	key, err := x509.ParsePKIXPublicKey(block.Bytes)
	if err != nil {
		return nil, fmt.Errorf("failed to parse public key: %w", err)
	}
	return key, nil
}

// PublicKeyMatches reports whether a PEM-encoded public key is the same key as
// key. It compares the parsed keys, so it ignores differences in the encoding.
func PublicKeyMatches(key crypto.PublicKey, publicKeyPEM string) (bool, error) {
	other, err := ParsePublicKey(publicKeyPEM)
	if err != nil {
		return false, err
	}
	eq, ok := key.(interface{ Equal(crypto.PublicKey) bool })
	if !ok {
		return false, fmt.Errorf("unsupported public key type %T", key)
	}
	return eq.Equal(other), nil
}

// Write writes a credential file that only the current user can read. It
// refuses to overwrite an existing file, to avoid losing a private key. If
// writing fails, it removes the partially written file.
func Write(path string, c *Credential) error {
	b, err := json.MarshalIndent(c, "", "  ")
	if err != nil {
		return err
	}
	return writeNewFile(path, append(b, '\n'), 0600)
}

// writeNewFile writes b to a new file with the given permissions, refusing to
// overwrite an existing file. If writing fails, it removes the file.
func writeNewFile(path string, b []byte, perm os.FileMode) error {
	out, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, perm)
	if errors.Is(err, os.ErrExist) {
		return fmt.Errorf("%s already exists, refusing to overwrite it", path)
	} else if err != nil {
		return err
	}
	_, err = out.Write(b)
	if err == nil {
		// Sync so that a crash doesn't leave an empty file, e.g. for a key
		// whose public half is registered later.
		err = out.Sync()
	}
	if closeErr := out.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		os.Remove(path)
		return err
	}
	return nil
}

// Load reads and validates a credential file. If the file contains a private
// key, the key must be parseable and the file must only be readable by the
// current user.
func Load(path string) (*Credential, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	c := &Credential{}
	if err := json.Unmarshal(b, c); err != nil {
		return nil, fmt.Errorf("failed to parse credential file %s: %w", path, err)
	}
	if err := c.validate(); err != nil {
		return nil, fmt.Errorf("credential file %s: %w", path, err)
	}
	if c.PrivateKey == "" {
		return c, nil
	}
	if _, err := ParsePrivateKey(c.PrivateKey); err != nil {
		return nil, fmt.Errorf("credential file %s: %w", path, err)
	}
	// Like ssh, refuse to use a private key that other users can read. Users
	// copy these files between machines, and may lose the mode on the way.
	if runtime.GOOS != "windows" {
		fi, err := os.Stat(path)
		if err != nil {
			return nil, err
		}
		if perm := fi.Mode().Perm(); perm&0077 != 0 {
			return nil, fmt.Errorf("credential file %s contains a private key but can be read by other users (mode %o); run 'chmod 600 %s'", path, perm, path)
		}
	}
	return c, nil
}

func (c *Credential) validate() error {
	if c.Type != fileType {
		return fmt.Errorf("type is %q, want %q", c.Type, fileType)
	}
	if err := c.account.validate(); err != nil {
		return err
	}
	if c.TokenURI == "" {
		return fmt.Errorf("missing %q", "token_uri")
	}
	// Clients send the signed assertion to token_uri, so a tampered token_uri
	// could send it to another server, which could then replay it against the
	// real token endpoint. Require it to use HTTPS on the audience's host.
	tokenURI, err := parseHTTPSURL("token_uri", c.TokenURI)
	if err != nil {
		return err
	}
	if tokenURI.Host != c.AccountsDomain() {
		return fmt.Errorf("token_uri host %q doesn't match audience host %q", tokenURI.Host, c.AccountsDomain())
	}
	return nil
}

func parseHTTPSURL(name, value string) (*url.URL, error) {
	u, err := url.Parse(value)
	if err != nil {
		return nil, fmt.Errorf("invalid %s %q: %w", name, value, err)
	}
	if u.Scheme != "https" || u.Host == "" {
		return nil, fmt.Errorf("invalid %s %q, want an https:// URL", name, value)
	}
	if u.User != nil || u.Fragment != "" {
		return nil, fmt.Errorf("invalid %s %q, want a URL without user info or fragment", name, value)
	}
	return u, nil
}
