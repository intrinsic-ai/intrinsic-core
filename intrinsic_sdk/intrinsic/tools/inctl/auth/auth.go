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

// Package auth manages API keys in a local config files.
package auth

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"

	log "github.com/golang/glog"
	"google.golang.org/grpc/metadata"
)

const (
	// EnvProd is the production environment.
	EnvProd = "prod"
	// EnvStaging is the staging environment.
	EnvStaging = "staging"
	// EnvDev is the development environment.
	EnvDev = "dev"

	portalDomainProd      = "flowstate.intrinsic.ai"
	portalDomainStaging   = "flowstate-qa.intrinsic.ai"
	portalDomainDev       = "flowstate-dev.intrinsic.ai"
	accountsDomainProd    = "accounts.intrinsic.ai"
	accountsDomainStaging = "accounts-qa.intrinsic.ai"
	accountsDomainDev     = "accounts-dev.intrinsic.ai"
	assetsDomainProd      = "assets.intrinsic.ai"
	assetsDomainStaging   = "assets-qa.intrinsic.ai"
	assetsDomainDev       = "assets-dev.intrinsic.ai"
)

// AllEnvs is the list of all supported Intrinsic environments.
var AllEnvs = []string{EnvProd, EnvStaging, EnvDev}

// IsValidEnv reports whether env is one of the supported Intrinsic environments.
func IsValidEnv(env string) bool {
	switch env {
	case EnvProd, EnvStaging, EnvDev:
		return true
	default:
		return false
	}
}

// PortalDomain returns the Flowstate portal domain for the given environment, or "" if unknown.
func PortalDomain(env string) string {
	switch env {
	case EnvProd:
		return portalDomainProd
	case EnvStaging:
		return portalDomainStaging
	case EnvDev:
		return portalDomainDev
	default:
		return ""
	}
}

// AccountsDomain returns the accounts service domain for the given environment, or "" if unknown.
func AccountsDomain(env string) string {
	switch env {
	case EnvProd:
		return accountsDomainProd
	case EnvStaging:
		return accountsDomainStaging
	case EnvDev:
		return accountsDomainDev
	default:
		return ""
	}
}

// AssetsDomain returns the asset catalog domain for the given environment, or "" if unknown.
func AssetsDomain(env string) string {
	switch env {
	case EnvProd:
		return assetsDomainProd
	case EnvStaging:
		return assetsDomainStaging
	case EnvDev:
		return assetsDomainDev
	default:
		return ""
	}
}

// ComputeDomain returns the cloud endpoints domain for a compute project, or "" if project is empty.
func ComputeDomain(project string) string {
	if project == "" {
		return ""
	}
	return fmt.Sprintf("www.endpoints.%s.cloud.goog", project)
}

const (
	// LINT.IfChange

	// AliasDefaultToken is the alias under which the default token is stored.
	AliasDefaultToken = "default"

	storeDirectory      = "intrinsic/projects"
	orgStoreDirectory   = "intrinsic/organizations"
	envStoreDirectory   = "intrinsic/environments"
	projectEnvIndexFile = "projects.json"
	authConfigExtension = ".user-token"

	// LINT.ThenChange(//intrinsic_sdk/intrinsic/util/grpc/auth.py, //intrinsic_sdk/intrinsic/util/grpc/auth.cc)

	directoryMode os.FileMode = 0o700
	fileMode      os.FileMode = 0o600

	// tokenExchangeServer is the address of the token exchange server.
	// Points to the GRPC gateway.
	tokenExchangeServer = portalDomainProd

	// NoLoginHint is the hint shown when the user does not have an API key configured.
	NoLoginHint = "\n\tIt seems like you don't have an API key configured. Did you run 'inctl auth login'?\n\n"

	// envInDebugAuthStore is the environment variable used to trigger debug logging when reading from the auth store.
	envInDebugAuthStore = "INDEBUG_AUTHSTORE"
)

var debugAuthStore, _ = strconv.ParseBool(os.Getenv(envInDebugAuthStore))

const (
	// KeyProject is used as central flag name for passing a project name to inctl.
	KeyProject = "project"
	// KeyOrganization is used as central flag name for passing an organization name to inctl.
	KeyOrganization = "org"
	// KeyCluster is used as central flag name for passing a cluster name to inctl.
	KeyCluster = "cluster"
	// KeyEnvironment is used as central flag name for passing an environment name to inctl.
	//
	// The environment can be one of prod, staging or dev.
	KeyEnvironment = "env"
)

// RFC3339Time is type alias to correct (un)marshaling time.Time in RFC3339 format
type RFC3339Time time.Time

func (t *RFC3339Time) String() string {
	return time.Time(*t).Format(time.RFC3339)
}

// UnmarshalText implements encoding.TextUnmarshaler interface to unmarshal
// from RFC3339 formatted timestamp
func (t *RFC3339Time) UnmarshalText(text []byte) error {
	tx, err := time.Parse(time.RFC3339, string(text))
	if err != nil {
		return err
	}
	*t = RFC3339Time(tx)
	return nil
}

// MarshalText implements encoding.TextMarshaler interface to output
// timestamp in RFC3339 format.
func (t *RFC3339Time) MarshalText() (text []byte, err error) {
	return []byte((time.Time(*t)).Format(time.RFC3339)), nil
}

// OrgInfo encapsulates the information needed to use organization names in inctl.
type OrgInfo struct {
	Organization string `json:"org"`
	Project      string `json:"project"`
	Environment  string `json:"env,omitempty"`
}

// ProjectToken represents cloud project bound API Token for user authorization
type ProjectToken struct {
	APIKey string `json:"apiKey"`
	// Reserved for future use, as we do not have this information yet
	ValidUntil *RFC3339Time `json:"validUntil,omitempty"`
}

// Validate performs validation of API Token
func (p *ProjectToken) Validate() error {
	if p == nil {
		return fmt.Errorf("nil token")
	}
	if p.ValidUntil != nil {
		if time.Now().After(time.Time(*p.ValidUntil)) {
			return fmt.Errorf("project token expired: %s", p.ValidUntil)
		}
	}
	if p.APIKey == "" {
		return fmt.Errorf("missing api key")
	}

	return nil
}

func (p *ProjectToken) GetRequestMetadata(_ context.Context, _ ...string) (map[string]string, error) {
	return map[string]string{
		"authorization": fmt.Sprintf("Bearer %s", p.APIKey),
	}, p.Validate()
}

// RequireTransportSecurity always return true to protect credentials
func (p *ProjectToken) RequireTransportSecurity() bool {
	return true
}

// HTTPAuthorization sets Authorization header to given request using project token.
func (p *ProjectToken) HTTPAuthorization(req *http.Request) (*http.Request, error) {
	req.Header.Set("Authorization", fmt.Sprintf("Bearer %s", p.APIKey))
	return req, p.Validate()
}

type asIDTokenCredentialsOptions struct {
	apiKeyTokenSourceOptions    []APIKeyTokenSourceOption
	tokenExchangeServiceAddress string
}

// AsIDTokenCredentialsOption is a functional option for [ProjectToken.AsIDTokenCredentials].
type AsIDTokenCredentialsOption = func(o *asIDTokenCredentialsOptions)

// WithAPIKeyTokenSourceOptions adds options for creating an [APIKeyTokenSource].
func WithAPIKeyTokenSourceOptions(options ...APIKeyTokenSourceOption) AsIDTokenCredentialsOption {
	return func(opts *asIDTokenCredentialsOptions) {
		opts.apiKeyTokenSourceOptions = append(opts.apiKeyTokenSourceOptions, options...)
	}
}

// WithTokenExchangeServiceAddress sets the address of the token exchange service.
func WithTokenExchangeServiceAddress(address string) AsIDTokenCredentialsOption {
	return func(opts *asIDTokenCredentialsOptions) {
		opts.tokenExchangeServiceAddress = address
	}
}

// AsIDTokenCredentials allows converting Intrinsic API Tokens to Google ID Tokens
// on the fly as [credentials.PerRPCCredentials] implementation.
// This is useful for contacting services which don't accept Intrinsic API Tokens,
// but we want to use this infrastructure to authorize users to them.
func (p *ProjectToken) AsIDTokenCredentials(options ...AsIDTokenCredentialsOption) (*APIKeyTokenSource, error) {
	opts := &asIDTokenCredentialsOptions{
		tokenExchangeServiceAddress: tokenExchangeServer,
	}
	for _, opt := range options {
		opt(opts)
	}

	tsc, err := NewTokensServiceClient(http.DefaultClient, opts.tokenExchangeServiceAddress)
	if err != nil {
		return nil, fmt.Errorf("cannot create token exchange: %w", err)
	}
	return NewAPIKeyTokenSource(p.APIKey, tsc, opts.apiKeyTokenSourceOptions...), nil
}

// NewEnvTokenCredentials creates PerRPCCredentials that lazily exchange the given API key
// for an ID token against the token exchange service of the specified environment.
func NewEnvTokenCredentials(env, apiKey string, options ...APIKeyTokenSourceOption) (*APIKeyTokenSource, error) {
	pt := &ProjectToken{APIKey: apiKey}
	if err := pt.Validate(); err != nil {
		return nil, err
	}
	// Token exchange uses the HTTP/JSON gRPC-gateway (/api/v1/accountstokens:idtoken)
	// hosted on the portal domain (flowstate*.intrinsic.ai), which proxies requests
	// to AccountsTokensService in the accounts service.
	addr := PortalDomain(env)
	if addr == "" {
		return nil, fmt.Errorf("unknown environment %q", env)
	}
	return pt.AsIDTokenCredentials(
		WithTokenExchangeServiceAddress(addr),
		WithAPIKeyTokenSourceOptions(options...),
	)
}

// ProjectConfiguration contains list of API tokens related to given project
type ProjectConfiguration struct {
	Name string `json:"name"`
	// Tokens map individual API tokens for given project.
	// It is a map of alias: {api_key...}
	Tokens map[string]*ProjectToken `json:"tokens,omitempty"`

	// LastUpdated tracks when the file was last written by store, may be omitted
	LastUpdated *RFC3339Time `json:"lastUpdated,omitempty"`
}

// SetCredentials sets given apiKey to given alias in project configuration and optionally setting validity period.
func (p *ProjectConfiguration) SetCredentials(alias string, apiKey string, validUntil ...time.Time) (*ProjectConfiguration, error) {
	token := &ProjectToken{
		APIKey: apiKey,
	}
	if len(validUntil) > 0 && !validUntil[0].IsZero() {
		expires := RFC3339Time(validUntil[0])
		token.ValidUntil = &expires
	}
	p.Tokens[alias] = token

	return p, token.Validate()
}

// SetDefaultCredentials sets given apiKey to default alias, optionally setting validity period
func (p *ProjectConfiguration) SetDefaultCredentials(apiKey string, validUntil ...time.Time) (*ProjectConfiguration, error) {
	return p.SetCredentials(AliasDefaultToken, apiKey, validUntil...)
}

// HasCredentials checks if given project configuration has apiKey assigned to given alias.
func (p *ProjectConfiguration) HasCredentials(alias string) bool {
	_, ok := p.Tokens[alias]
	return ok
}

// GetCredentials returns ProjectToken object assigned to given alias or error if
// alias was not found.
func (p *ProjectConfiguration) GetCredentials(alias string) (*ProjectToken, error) {
	token, ok := p.Tokens[alias]
	if !ok {
		return nil, fmt.Errorf("token with alias '%s' not found", alias)
	}
	return token, nil
}

// GetDefaultCredentials returns ProjectToken object assigned to default alias,
// or error if not found.
func (p *ProjectConfiguration) GetDefaultCredentials() (*ProjectToken, error) {
	return p.GetCredentials(AliasDefaultToken)
}

// Store provides access to a collection of ProjectConfigurations stored as
// files in the users config directory.
type Store struct {
	// GetConfigDirFx is an indirection allowing to use custom config dirs in tests.
	GetConfigDirFx func() (string, error)
}

// DefaultStore is default instance of [Store]
var DefaultStore = NewStore()

// NewStore returns a new Store instance.
func NewStore() *Store {
	return &Store{}
}

func (s *Store) getConfigDir() (string, error) {
	if s.GetConfigDirFx == nil {
		return os.UserConfigDir()
	}
	return s.GetConfigDirFx()
}

func (s *Store) getStoreLocation() (string, error) {
	configDir, err := s.getConfigDir()
	return filepath.Join(configDir, storeDirectory), err
}

func (s *Store) getConfigurationFilename(projectName string) (string, error) {
	if projectName == "" {
		return "", fmt.Errorf("project name is required")
	}
	storeDir, err := s.getStoreLocation()
	if err != nil {
		return "", fmt.Errorf("cannot find configurations: %w", err)
	}
	projectFilename := projectName + authConfigExtension
	return filepath.Join(storeDir, projectFilename), nil
}

// NewConfiguration returns a new, empty ProjectConfiguration for the given
// project name.
func NewConfiguration(name string) *ProjectConfiguration {
	return &ProjectConfiguration{
		Name:        name,
		Tokens:      make(map[string]*ProjectToken, 0),
		LastUpdated: nil,
	}
}

// GetConfiguration loads the credentials configuration for projectName. When
// the project's environment is recorded in the local project-to-environment
// index (or resolved by a registered fallback resolver), it prefers the
// environment configuration and falls back to the per-project configuration.
// When the environment is unknown locally, it checks for an existing
// per-project configuration first before falling back to the prod environment
// configuration so non-prod projects do not silently load prod credentials.
func (s *Store) GetConfiguration(projectName string) (*ProjectConfiguration, error) {
	if env, ok := s.LookupProjectEnv(projectName); ok {
		if cfg, err := s.GetEnvConfiguration(env); err == nil {
			return cfg, nil
		} else if !errors.Is(err, os.ErrNotExist) {
			return nil, fmt.Errorf("failed to load environment configuration for %q: %w", env, err)
		}
		// TODO: (b/530456416) remove fallback to project
		return s.GetProjectConfiguration(projectName)
	}

	// TODO: (b/530456416) remove fallback to project
	if cfg, err := s.GetProjectConfiguration(projectName); err == nil {
		return cfg, nil
	} else if !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	return s.GetEnvConfiguration(EnvProd)
}

// GetProjectConfiguration reads the configuration for a given project from persistent storage.
// It explicitly does not fall back to environment configurations.
func (s *Store) GetProjectConfiguration(projectName string) (*ProjectConfiguration, error) {
	filename, err := s.getConfigurationFilename(projectName)
	if err != nil {
		return nil, fmt.Errorf("cannot open configuration for project name %q: %w", projectName, err)
	}
	cfg, err := readConfigurationFromFile(filename)
	if err != nil {
		return nil, fmt.Errorf("cannot read project configuration: %w", err)
	}
	return cfg, nil
}

func authDebug(format string, args ...any) {
	if debugAuthStore {
		fmt.Fprintf(os.Stderr, format+"\n", args...)
	}
}

func readConfigurationFromFile(filename string) (*ProjectConfiguration, error) {
	authDebug("AUTHSTORE_READ_ATTEMPT=%s", filename)
	file, err := os.Open(filename)
	if err != nil {
		return nil, fmt.Errorf("cannot open configuration file: %w", err)
	}
	defer file.Close()

	var result ProjectConfiguration
	if err := json.NewDecoder(file).Decode(&result); err != nil {
		return nil, fmt.Errorf("cannot read configuration: %w", err)
	}
	// ensure that tokens are always populated
	if result.Tokens == nil {
		result.Tokens = map[string]*ProjectToken{}
	}

	authDebug("AUTHSTORE_READ_KEY_FILE=%s", filename)
	return &result, nil
}

// WriteConfiguration writes the given project configuration to the store.
func (s *Store) WriteConfiguration(config *ProjectConfiguration) error {
	filename, err := s.getConfigurationFilename(config.Name)
	if err != nil {
		return fmt.Errorf("error getting configuration filename: %w", err)
	}
	if err := writeConfigToFile(config, filename); err != nil {
		return fmt.Errorf("failed to write configuration: %w", err)
	}
	return nil
}

// writeJSONFile atomically writes v as indented JSON to filename (0600) by
// writing and syncing a temporary file in the same directory before renaming.
func writeJSONFile(filename string, v any) (err error) {
	dir := filepath.Dir(filename)
	if err := os.MkdirAll(dir, directoryMode); err != nil {
		return fmt.Errorf("create target directory: %w", err)
	}

	tmp, err := os.CreateTemp(dir, ".tmp-*")
	if err != nil {
		return fmt.Errorf("create temp file: %w", err)
	}
	tmpPath := tmp.Name()
	defer func() {
		if err != nil {
			_ = tmp.Close()
			_ = os.Remove(tmpPath)
		}
	}()

	if err = tmp.Chmod(fileMode); err != nil {
		return fmt.Errorf("chmod temp file: %w", err)
	}
	encoder := json.NewEncoder(tmp)
	encoder.SetIndent("", "  ")
	if err = encoder.Encode(v); err != nil {
		return fmt.Errorf("serialize json: %w", err)
	}
	if err = tmp.Sync(); err != nil {
		return fmt.Errorf("sync temp file: %w", err)
	}
	if err = tmp.Close(); err != nil {
		return fmt.Errorf("close temp file: %w", err)
	}
	if err = os.Rename(tmpPath, filename); err != nil {
		return fmt.Errorf("rename temp file: %w", err)
	}
	return nil
}

func writeConfigToFile(config *ProjectConfiguration, filename string) error {
	// update last modified in UTC time
	now := RFC3339Time(time.Now().UTC())
	config.LastUpdated = &now
	return writeJSONFile(filename, config)
}

// ListConfigurations gives a list of known configurations. It works on
// filesystem level and does not attempt to read the content of configuration.
// Membership in this list does not guarantee valid configuration for given name
// exists. Results is not sorted and is returned in same order as blobbed on
// filesystem.
func (s *Store) ListConfigurations() ([]string, error) {
	storeLocation, err := s.getStoreLocation()
	if err != nil {
		return nil, fmt.Errorf("cannot find configuration store: %w", err)
	}

	globPattern := filepath.Join(storeLocation, "*"+authConfigExtension)
	matches, err := filepath.Glob(globPattern)
	if err != nil {
		panic(fmt.Errorf("invalid glob pattern, programmer error: %w", err))
	}
	if len(matches) == 0 {
		// this is valid response, there are no projects found.
		return nil, nil
	}
	result := make([]string, 0, len(matches))
	for _, match := range matches {
		filename := filepath.Base(match)
		result = append(result, strings.TrimSuffix(filename, authConfigExtension))
	}

	return result, nil
}

// RemoveConfiguration removes the stored configuration for the given project
// name. Returns nil if no such configuration exists.
func (s *Store) RemoveConfiguration(name string) error {
	filename, err := s.getConfigurationFilename(name)
	if err != nil {
		return fmt.Errorf("cannot remove configuration: %w", err)
	}
	if err := os.Remove(filename); err != nil {
		return err
	}
	_ = s.RemoveProjectEnv(name)
	return nil
}

// AuthorizeContext retrieves the default credentials for the given project and adds authorization
// information directly to a context derived from the given context. If the given context already
// has authorization information this function will *not* modify the context.
//
// Always prefer using [ProjectToken] as per-RPC credentials where possible. This is a fallback that
// enables passing API keys over insecure boundaries and must be used carefully.
//
// Warning: This writes an "authorization" header (outgoing metadata) to the context. Only one such
// header is permitted on requests. A context authorized with this method must never be used with a
// connection that specifies per-RPC credentials that also write to the "authorization" header.
// Prominent examples of per-RPC credentials that must not be used with this method are
// [oauth.TokenSource] (used for default credentials) and [ProjectToken].
func (s *Store) AuthorizeContext(ctx context.Context, projectName string) (context.Context, error) {
	configuration, err := s.GetConfiguration(projectName)
	if err != nil {
		return ctx, fmt.Errorf("cannot get configuration: %w", err)
	}
	pt, err := configuration.GetDefaultCredentials()
	if err != nil {
		return ctx, fmt.Errorf("cannot get default credentials: %w", err)
	}
	if err := pt.Validate(); err != nil {
		return ctx, fmt.Errorf("invalid credentials: %w", err)
	}
	md, ok := metadata.FromOutgoingContext(ctx)
	if ok && len(md.Get("authorization")) > 0 {
		return ctx, nil
	}
	return metadata.AppendToOutgoingContext(ctx, "authorization", fmt.Sprintf("Bearer %s", pt.APIKey)), nil
}

func (s *Store) orgStoreLocation() (string, error) {
	configDir, err := s.getConfigDir()
	if err != nil {
		return "", fmt.Errorf("get config directory: %w", err)
	}

	return filepath.Join(configDir, orgStoreDirectory), nil
}

func (s *Store) orgFilename(name string) (string, error) {
	orgDir, err := s.orgStoreLocation()
	if err != nil {
		return "", fmt.Errorf("get config directory: %w", err)
	}

	return filepath.Join(orgDir, fmt.Sprintf("%s.json", name)), nil
}

// WriteOrgInfo writes the information we have about an org to file
func (s *Store) WriteOrgInfo(o *OrgInfo) error {
	filename, err := s.orgFilename(o.Organization)
	if err != nil {
		return err
	}
	if err := writeJSONFile(filename, o); err != nil {
		return err
	}

	if o.Project != "" && IsValidEnv(o.Environment) {
		if err := s.SetProjectEnv(o.Project, o.Environment); err != nil {
			return fmt.Errorf("update project environment index: %w", err)
		}
	}
	return nil
}

// ReadOrgInfo reads the information about an organization previously written to the auth store.
func (s *Store) ReadOrgInfo(orgName string) (OrgInfo, error) {
	filename, err := s.orgFilename(orgName)
	if err != nil {
		return OrgInfo{}, err
	}

	authDebug("AUTHSTORE_READ_ATTEMPT=%s", filename)

	file, err := os.Open(filename)
	if err != nil {
		return OrgInfo{}, fmt.Errorf("open configuration: %w", err)
	}
	defer file.Close()

	ret := OrgInfo{}
	if err := json.NewDecoder(file).Decode(&ret); err != nil {
		return OrgInfo{}, fmt.Errorf("deserialize configuration: %w", err)
	}

	return ret, nil
}

// ReadOrgInfoForProject reads the stored OrgInfo matching (org, project).
// When org is unqualified and project is non-empty, it checks the qualified
// "org@project" entry first before falling back to bare "org" (only when the
// bare entry does not belong to a different project).
func (s *Store) ReadOrgInfoForProject(org, project string) (OrgInfo, error) {
	if project != "" && !strings.Contains(org, "@") {
		qualified := org + "@" + project
		info, err := s.ReadOrgInfo(qualified)
		if err == nil {
			return info, nil
		}
		if !errors.Is(err, os.ErrNotExist) {
			return OrgInfo{}, err
		}
		if bareInfo, bareErr := s.ReadOrgInfo(org); bareErr == nil {
			if bareInfo.Project == "" || bareInfo.Project == project {
				return bareInfo, nil
			}
		}
		return OrgInfo{}, err
	}
	return s.ReadOrgInfo(org)
}

// RemoveOrgInfo deletes the organization configuration file.
// Note that if a user still has access to this organization,
// this configuration will be recreated on the next `inctl auth login`.
func (s *Store) RemoveOrgInfo(org string) error {
	filename, err := s.orgFilename(org)
	if err != nil {
		return fmt.Errorf("org filename: %w", err)
	}
	authDebug("AUTHSTORE_REMOVE_ATTEMPT=%s", filename)
	if err := os.Remove(filename); err != nil && !os.IsNotExist(err) {
		return fmt.Errorf("remove: %w", err)
	}
	return nil
}

// ListOrgs gives a list of known organizations. It works on
// filesystem level and does not attempt to read the content of configuration.
// Results are not sorted and the order may change at any time.
func (s *Store) ListOrgs() ([]string, error) {
	storeLocation, err := s.orgStoreLocation()
	if err != nil {
		return nil, fmt.Errorf("cannot find configuration store: %w", err)
	}

	globPattern := filepath.Join(storeLocation, "*.json")
	matches, err := filepath.Glob(globPattern)
	if err != nil {
		panic(fmt.Errorf("invalid glob pattern, programmer error: %w", err))
	}
	if len(matches) == 0 {
		// this is valid response, there are no organizations found.
		return nil, nil
	}

	result := make([]string, 0, len(matches))
	for _, match := range matches {
		filename := filepath.Base(match)
		result = append(result, strings.TrimSuffix(filename, ".json"))
	}

	return result, nil
}

// RemoveOrganization removes the named organization (and any paired short/qualified
// alias pointing to the same organization and project) from the store, along with
// its associated project if no other organization references it. Reference check
// is done to ensure users belonging to multiple organizations in single
// multi-tenancy project don't lose project credentials when removing
// only one organization.
func (s *Store) RemoveOrganization(name string) error {
	orgs, err := s.ListOrgs()
	if err != nil {
		return err
	}

	shortName, reqProject, hasAt := strings.Cut(name, "@")
	toRemove := make(map[string]bool)

	var info OrgInfo
	if hasAt {
		if shortName == "" || reqProject == "" {
			return fmt.Errorf("organization not found: %w", os.ErrNotExist)
		}
		if qInfo, qErr := s.ReadOrgInfo(name); qErr == nil {
			info = qInfo
			toRemove[name] = true
			if sInfo, sErr := s.ReadOrgInfo(shortName); sErr == nil && sInfo.Project == info.Project {
				toRemove[shortName] = true
			}
		} else if !errors.Is(qErr, os.ErrNotExist) {
			return fmt.Errorf("organization not found: %w", qErr)
		} else {
			sInfo, sErr := s.ReadOrgInfo(shortName)
			if sErr != nil || sInfo.Project != reqProject {
				return fmt.Errorf("organization not found: %w", qErr)
			}
			info = sInfo
			toRemove[shortName] = true
		}
	} else {
		// Unqualified name: scan all matching bare and qualified entries so a
		// legacy bare org.json cannot bypass multi-project ambiguity checks.
		var matches []struct {
			name string
			info OrgInfo
		}
		projects := make(map[string]bool)
		for _, candidate := range orgs {
			candShort, _, _ := strings.Cut(candidate, "@")
			if candShort != shortName {
				continue
			}
			candInfo, cErr := s.ReadOrgInfo(candidate)
			if cErr != nil {
				continue
			}
			matches = append(matches, struct {
				name string
				info OrgInfo
			}{name: candidate, info: candInfo})
			projects[candInfo.Project] = true
		}
		if len(matches) == 0 {
			return fmt.Errorf("organization not found: %w", os.ErrNotExist)
		}
		if len(projects) > 1 {
			options := make([]string, 0, len(projects))
			for project := range projects {
				options = append(options, shortName+"@"+project)
			}
			slices.Sort(options)
			return fmt.Errorf("organization %q is ambiguous; please specify one of: %s", name, strings.Join(options, ", "))
		}
		info = matches[0].info
		for _, m := range matches {
			toRemove[m.name] = true
		}
	}

	associatedProject := info.Project
	deleteProject := true

	for _, orgName := range orgs {
		if toRemove[orgName] {
			continue
		}
		orgInfo, err := s.ReadOrgInfo(orgName)
		if err != nil {
			// we should not hit this unless some "data race" happened
			continue
		}
		if orgInfo.Project == associatedProject {
			deleteProject = false
		}
	}

	for orgName := range toRemove {
		filename, err := s.orgFilename(orgName)
		if err != nil {
			return err
		}
		if err := os.Remove(filename); err != nil {
			return fmt.Errorf("cannot remove organization %q: %w", orgName, err)
		}
	}

	if deleteProject {
		// we are going to delete project only if there is only one organization
		// using it. If there are more than one, we are leaving project intact
		err = s.RemoveConfiguration(associatedProject)
		if err != nil {
			// failure to remove project is not considered failure to remove org.
			log.Warningf("cannot remove project configuration: %s", err)
		}
		_ = s.RemoveProjectEnv(associatedProject)
	}

	return nil
}

// RemoveAllKnownCredentials removes all known organizations, environments, and projects
// from authorization store. It operates on filesystem and does not attempt
// to read credentials. Use for full removal of credentials.
func (s *Store) RemoveAllKnownCredentials() error {
	location, err := s.getStoreLocation()
	if err != nil {
		return err
	}
	err = filepath.WalkDir(location, s.deleteFiles)
	if err != nil {
		return err
	}
	location, err = s.orgStoreLocation()
	if err != nil {
		return err
	}

	err = filepath.WalkDir(location, s.deleteFiles)
	if err != nil {
		return err
	}

	location, err = s.getEnvStoreLocation()
	if err != nil {
		return err
	}

	return filepath.WalkDir(location, s.deleteFiles)
}

func (s *Store) deleteFiles(path string, de fs.DirEntry, err error) error {
	if err != nil {
		if de == nil || de.IsDir() {
			return fs.SkipDir
		}
		return err
	}

	// we are retaining directory structure.
	if !de.IsDir() {
		if err = os.Remove(path); err != nil {
			// if we fail to remove a file, we just move on.
			log.Warningf("cannot remove %s: %s", path, err)
		}
	}
	return nil
}

func (s *Store) GetEnvConfiguration(env string) (*ProjectConfiguration, error) {
	filename, err := s.getEnvConfigurationFilename(env)
	if err != nil {
		return nil, fmt.Errorf("cannot open configuration for environment %q: %w", env, err)
	}
	cfg, err := readConfigurationFromFile(filename)
	if err != nil {
		return nil, fmt.Errorf("cannot read env configuration: %w", err)
	}
	return cfg, nil
}

func (s *Store) getEnvConfigurationFilename(env string) (string, error) {
	if env == "" {
		return "", fmt.Errorf("environment name is required")
	}

	storeDir, err := s.getEnvStoreLocation()
	if err != nil {
		return "", fmt.Errorf("cannot find env configurations: %w", err)
	}

	envFilename := env + authConfigExtension
	return filepath.Join(storeDir, envFilename), nil
}

func (s *Store) getEnvStoreLocation() (string, error) {
	configDir, err := s.getConfigDir()
	return filepath.Join(configDir, envStoreDirectory), err
}

// WriteEnvConfiguration writes the given environment configuration to the store.
func (s *Store) WriteEnvConfiguration(config *ProjectConfiguration) error {
	filename, err := s.getEnvConfigurationFilename(config.Name)
	if err != nil {
		return fmt.Errorf("error getting env config filename: %w", err)
	}
	if err := writeConfigToFile(config, filename); err != nil {
		return fmt.Errorf("failed to write environment configuration: %w", err)
	}
	return nil
}

// UpsertEnvConfig sets the given apiKey to the given alias in the environment
// configuration and writes it to the store.
func (s *Store) UpsertEnvConfig(envName, alias, apiKey string) error {
	var config *ProjectConfiguration
	var err error

	config, err = s.GetEnvConfiguration(envName)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			return fmt.Errorf("cannot load '%s' configuration: %w", envName, err)
		}
		config = NewConfiguration(envName)
	}

	config, err = config.SetCredentials(alias, apiKey)
	if err != nil {
		return fmt.Errorf("aborting, invalid credentials: %w", err)
	}

	if err = s.WriteEnvConfiguration(config); err != nil {
		return fmt.Errorf("error writing env config: %w", err)
	}

	return nil
}

// UpsertProjectConfig sets the given apiKey to the given alias in the project
// configuration and writes it to the store.
// TODO: (b/530456416) remove fallback to project. We write to the project as well
// for a migration period to ensure backward compatibility with older clients.
func (s *Store) UpsertProjectConfig(projectName, alias, apiKey string) error {
	var config *ProjectConfiguration
	var err error

	config, err = s.GetProjectConfiguration(projectName)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			return fmt.Errorf("cannot load '%s' configuration: %w", projectName, err)
		}
		config = NewConfiguration(projectName)
	}

	config, err = config.SetCredentials(alias, apiKey)
	if err != nil {
		return fmt.Errorf("aborting, invalid credentials: %w", err)
	}

	if err = s.WriteConfiguration(config); err != nil {
		return fmt.Errorf("error writing project config: %w", err)
	}

	return nil
}

func (s *Store) getProjectEnvIndexFilename() (string, error) {
	storeDir, err := s.getEnvStoreLocation()
	if err != nil {
		return "", fmt.Errorf("cannot find env configurations: %w", err)
	}
	return filepath.Join(storeDir, projectEnvIndexFile), nil
}

func (s *Store) readProjectEnvIndex() (map[string]string, error) {
	filename, err := s.getProjectEnvIndexFilename()
	if err != nil {
		return nil, err
	}
	authDebug("AUTHSTORE_READ_ATTEMPT=%s", filename)
	data, err := os.ReadFile(filename)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return map[string]string{}, nil
		}
		return nil, fmt.Errorf("read project environment index: %w", err)
	}
	index := map[string]string{}
	if err := json.Unmarshal(data, &index); err != nil {
		return nil, fmt.Errorf("decode project environment index: %w", err)
	}
	if index == nil {
		index = map[string]string{}
	}
	return index, nil
}

func (s *Store) writeProjectEnvIndex(index map[string]string) error {
	filename, err := s.getProjectEnvIndexFilename()
	if err != nil {
		return err
	}
	if err := writeJSONFile(filename, index); err != nil {
		return fmt.Errorf("write project environment index: %w", err)
	}
	return nil
}

// ProjectEnvResolver resolves the environment ("prod", "staging", or "dev") for
// a GCP project ID when not yet present in the local project-to-environment index.
type ProjectEnvResolver func(ctx context.Context, project string) (string, error)

const projectEnvResolverTimeout = 5 * time.Second

var (
	projectEnvResolverMu sync.RWMutex
	projectEnvResolver   ProjectEnvResolver
	projectEnvIndexMu    sync.Mutex
)

// RegisterProjectEnvResolver registers an optional fallback resolver used by
// Store.LookupProjectEnv when a project is not yet recorded in the local
// project-to-environment index. Passing nil clears the resolver.
func RegisterProjectEnvResolver(fn ProjectEnvResolver) {
	projectEnvResolverMu.Lock()
	defer projectEnvResolverMu.Unlock()
	projectEnvResolver = fn
}

func getProjectEnvResolver() ProjectEnvResolver {
	projectEnvResolverMu.RLock()
	defer projectEnvResolverMu.RUnlock()
	return projectEnvResolver
}

// LookupProjectEnv looks up the environment for projectName in the local
// project-to-environment index. On a local miss, if a fallback resolver was
// registered via RegisterProjectEnvResolver, it is queried and any valid result
// is best-effort persisted to the local index.
func (s *Store) LookupProjectEnv(projectName string) (string, bool) {
	if s == nil || projectName == "" {
		return "", false
	}
	if index, err := s.readProjectEnvIndex(); err == nil {
		if env, ok := index[projectName]; ok && IsValidEnv(env) {
			return env, true
		}
	}
	if resolver := getProjectEnvResolver(); resolver != nil {
		ctx, cancel := context.WithTimeout(context.Background(), projectEnvResolverTimeout)
		defer cancel()
		if env, err := resolver(ctx, projectName); err == nil && IsValidEnv(env) {
			_ = s.SetProjectEnv(projectName, env)
			return env, true
		}
	}
	return "", false
}

// ResolveEnv resolves the target environment name (one of EnvProd, EnvStaging,
// or EnvDev), defaulting to EnvProd if none of the inputs specify a valid
// environment.
//
// Arguments (checked in precedence order):
//   - env: explicit environment override (e.g. from --env); if non-empty, it is
//     returned verbatim so callers can validate it (e.g. via IsValidEnv or PortalDomain).
//   - org: organization name ("org" or "org@project"); stored OrgInfo.Environment
//     is checked first. When project is set and org is unqualified, "org@project"
//     is tried before bare "org", and a bare "org" entry is only used if its
//     stored project matches (or is empty).
//   - project: GCP project ID looked up in the local project-to-environment index
//     (or via the registered fallback resolver). If project is empty or misses,
//     any project recorded in OrgInfo or the "@project" suffix of org is also checked.
func (s *Store) ResolveEnv(env, org, project string) string {
	// 1. Explicit environment override wins verbatim so callers can validate it.
	if env != "" {
		return env
	}
	if s == nil {
		return EnvProd
	}

	// 2. Stored OrgInfo.Environment for the matching organization entry.
	orgEnv, orgProject := s.resolveEnvFromOrg(org, project)
	if orgEnv != "" {
		return orgEnv
	}

	// 3. Project-to-environment index (and optional fallback resolver), checking
	// the explicit project before any project derived from OrgInfo or "org@project".
	if e, ok := s.resolveEnvFromProject(project, orgProject); ok {
		return e
	}

	// 4. Default to production when no local metadata specifies an environment.
	return EnvProd
}

// resolveEnvFromOrg looks up the stored OrgInfo matching (org, project). If the
// matching entry records a valid Environment, it is returned; otherwise
// orgProject carries any project ID discovered from the OrgInfo or an
// "org@project" suffix so the caller can fall back to the project index.
func (s *Store) resolveEnvFromOrg(org, project string) (env, orgProject string) {
	if org == "" {
		return "", ""
	}
	if info, err := s.ReadOrgInfoForProject(org, project); err == nil {
		if IsValidEnv(info.Environment) {
			return info.Environment, ""
		}
		if info.Project != "" {
			return "", info.Project
		}
	}

	// Fall back to the "@project" suffix when no OrgInfo provided a project.
	if _, p, ok := strings.Cut(org, "@"); ok {
		return "", p
	}
	return "", ""
}

// resolveEnvFromProject checks the local project-to-environment index (and any
// registered fallback resolver) for project, falling back to fallbackProject if
// different.
func (s *Store) resolveEnvFromProject(project, fallbackProject string) (string, bool) {
	if e, ok := s.LookupProjectEnv(project); ok {
		return e, true
	}
	if fallbackProject != "" && fallbackProject != project {
		return s.LookupProjectEnv(fallbackProject)
	}
	return "", false
}

// ResolveProjectEnv returns the locally recorded environment for projectName,
// defaulting to EnvProd if the project is not present in the local index.
func (s *Store) ResolveProjectEnv(projectName string) string {
	return s.ResolveEnv("", "", projectName)
}

// SetProjectEnv records the environment associated with projectName in the
// local project-to-environment index.
func (s *Store) SetProjectEnv(projectName, env string) error {
	if projectName == "" {
		return fmt.Errorf("project name is required")
	}
	if !IsValidEnv(env) {
		return fmt.Errorf("unknown environment %q", env)
	}
	projectEnvIndexMu.Lock()
	defer projectEnvIndexMu.Unlock()

	index, err := s.readProjectEnvIndex()
	if err != nil {
		var syntaxErr *json.SyntaxError
		var typeErr *json.UnmarshalTypeError
		if errors.As(err, &syntaxErr) || errors.As(err, &typeErr) {
			log.Warningf("resetting corrupt project environment index: %v", err)
			index = map[string]string{}
		} else {
			return err
		}
	}
	if index[projectName] == env {
		return nil
	}
	index[projectName] = env
	return s.writeProjectEnvIndex(index)
}

// RemoveProjectEnv removes projectName from the local project-to-environment
// index if present.
func (s *Store) RemoveProjectEnv(projectName string) error {
	if projectName == "" {
		return nil
	}
	projectEnvIndexMu.Lock()
	defer projectEnvIndexMu.Unlock()

	index, err := s.readProjectEnvIndex()
	if err != nil {
		return err
	}
	if _, ok := index[projectName]; !ok {
		return nil
	}
	delete(index, projectName)
	return s.writeProjectEnvIndex(index)
}
