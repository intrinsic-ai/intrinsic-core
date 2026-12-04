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

package auth

import (
	"cmp"
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"net"
	"net/http"
	"os"
	"strings"

	"intrinsic/kubernetes/acl/identity"
	"intrinsic/tools/inctl/util/vmalias"

	"github.com/spf13/viper"
	"go.opencensus.io/plugin/ocgrpc"
	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials"
)

// defaultRetryPolicy is the default gRPC retry policy applied to cloud connections created by
// NewCloudConnection. It retries transient UNAVAILABLE errors up to 5 times with exponential
// backoff. Callers can opt out with WithDisableRetries or override it via WithDialOptions and
// grpc.WithDefaultServiceConfig.
const defaultRetryPolicy = `{
  "methodConfig": [{
    "name": [{}],
    "retryPolicy": {
      "maxAttempts": 5,
      "initialBackoff": "1s",
      "maxBackoff": "10s",
      "backoffMultiplier": 2.0,
      "retryableStatusCodes": ["UNAVAILABLE"]
    }
  }]
}`

// ConnectionOpts contains the options for creating a new gRPC connection to a cloud service.
type ConnectionOpts struct {
	env            string
	address        string
	project        string
	targetProject  string
	org            string
	opts           []grpc.DialOption
	apiKey         string
	cluster        string
	disableRetries bool

	// callbacks
	onIdentity func(u *identity.User)
}

// WithAddress sets the target service address or domain to use for the connection,
// taking precedence over targetProject and project for the gRPC dial target.
// If no port is specified, port 443 is assumed, and if no gRPC scheme is specified,
// "dns:///" is prepended.
func WithAddress(addr string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.address = addr
	}
}

// WithProject sets the cloud-project to use for the connection.
// If set together with WithOrg, the organization's API key will be used and the compute project's
// endpoint address will be resolved from the project provided. To connect to global services
// (e.g. accounts, assets, portal), pass WithAddress and WithEnv instead.
func WithProject(p string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.project = p
	}
}

// WithEnv sets environment to use for the connection.
func WithEnv(e string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.env = e
	}
}

// WithTargetProject sets the compute cloud-project to use for the connection.
// If set together with WithOrg / WithProject, the org and/or project's API key will be used but the
// compute endpoint address will be resolved using the project provided. To target global services
// (e.g. accounts, assets, portal), pass WithAddress and WithEnv instead.
func WithTargetProject(p string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.targetProject = p
	}
}

// WithOrg sets the organization to use for the connection.
func WithOrg(o string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.org = o
	}
}

// ConnectionOptsFunc is a function that can be used to configure the connection.
type ConnectionOptsFunc func(*ConnectionOpts)

// WithDialOptions sets the dial options to use for the connection.
func WithDialOptions(opts ...grpc.DialOption) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.opts = append(c.opts, opts...)
	}
}

// WithFlagValues sets the project, organization and cluster to use for the connection from the current inctl
// CLI flags such as --project, --org, --cluster and --env.
func WithFlagValues(v *viper.Viper) ConnectionOptsFunc {
	return func(opts *ConnectionOpts) {
		if p := v.GetString(KeyProject); p != "" {
			opts.project = p
		}
		if o := v.GetString(KeyOrganization); o != "" {
			opts.org = o
		}
		if c := v.GetString(KeyCluster); c != "" {
			opts.cluster = c
		}
		if env := v.GetString(KeyEnvironment); env != "" {
			opts.env = env
		}
	}
}

// WithAPIKey sets the API key to use for the connection.
// Skips loading the API key from the configuration store.
func WithAPIKey(k string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.apiKey = k
	}
}

// WithOnIdentityCallback sets a callback to be called with the identity of the authenticated user.
// Guaranteed to be called exactly once before the connection is returned.
func WithOnIdentityCallback(f func(u *identity.User)) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.onIdentity = f
	}
}

// WithCluster sets the target cluster to connect to via the cloud relay.
func WithCluster(cluster string) ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.cluster = cluster
	}
}

// WithDisableRetries disables the default gRPC retry policy on the cloud connection.
func WithDisableRetries() ConnectionOptsFunc {
	return func(c *ConnectionOpts) {
		c.disableRetries = true
	}
}

// ErrorDetails contains the error details for a failed connection.
// This is used to provide more details about the error to the user in PrintErrorDetails.
type ErrorDetails struct {
	Opts    *ConnectionOpts
	Env     string
	Message string
	Help    string
}

func (e *ErrorDetails) Error() string {
	var values []string
	for _, kv := range [][]string{
		{"address", e.Opts.address},
		{"project", e.Opts.project},
		{"targetProject", e.Opts.targetProject},
		{"org", e.Opts.org},
		{"env", e.Env},
		{"cluster", e.Opts.cluster},
	} {
		if kv[1] != "" {
			values = append(values, fmt.Sprintf("%s: %q", kv[0], kv[1]))
		}
	}
	msg := fmt.Sprintf("%s (%s)", e.Message, strings.Join(values, ", "))
	if e.Help != "" {
		msg = fmt.Sprintf("%s\n%s", msg, e.Help)
	}
	return msg
}

// ErrUnableToRetrieveToken is returned if the token cannot be retrieved.
var ErrUnableToRetrieveToken = errors.New("unable to retrieve token")

// ErrCredentialsRequired indicates that authentication information is missing for a cloud connection.
var ErrCredentialsRequired = errors.New("credentials required")

// NewCloudConnection creates a new gRPC connection to a cloud project.
//
// This should be used for all connections to cloud services from inctl. This ensures that the
// connection uses the correct authentication and adds the necessary metadata to the requests. It
// makes sure that the API key is valid before the connection is established.
//
// By default, transient UNAVAILABLE RPC errors are retried using exponential backoff. Pass
// WithDisableRetries to opt out, or WithDialOptions(grpc.WithDefaultServiceConfig(...)) to
// override the retry policy.
//
// Use either with:
//   - WithFlagValues (preferred): The organization and project to use for the connection will be read from
//     the current configuration in the inctl config or CLI flags. The organization ID will be added to
//     the request metadata if --org was specified.
//   - WithOrg: The organization to use for the connection. This will read the API key
//     from the organization and use it for the connection. Additionally, the organization ID will be
//     added to the request metadata.
//   - WithProject: The project to use for the connection. This will read the API key from the configuration
//     store for the given project and use it for the connection. No organization ID will be added to the request metadata.
//   - WithAddress & WithEnv: Connects directly to a global service domain/address using credentials
//     for the given environment without requiring a cloud project ID.
//   - WithOrg & WithProject: Both can be set; the API key of the organization will be used and
//     the compute endpoint address will be resolved from the project provided. For global services
//     (e.g. accounts, assets, portal), pass WithAddress and WithEnv instead.
func NewCloudConnection(ctx context.Context, optsFuncs ...ConnectionOptsFunc) (*grpc.ClientConn, error) {
	opts, tkSource, addMd, staticOpts, err := newOrLoadTokenSource(ctx, optsFuncs...)
	if err != nil {
		return nil, err
	}
	return newConnection(ctx, opts, tkSource, addMd, staticOpts)
}

// NewCloudClient creates a new http.Client that is authenticated for the cloud project.
//
// This should be used for all HTTP connections to cloud services from inctl. This ensures that the
// connection uses the correct authentication and adds the necessary metadata to the requests. It
// makes sure that the API key is valid before the connection is established.
//
// See NewCloudConnection for more details on how to configure the connection.
func NewCloudClient(ctx context.Context, optsFuncs ...ConnectionOptsFunc) (*http.Client, error) {
	_, tkSource, addMd, staticOpts, err := newOrLoadTokenSource(ctx, optsFuncs...)
	if err != nil {
		return nil, err
	}
	hc := &http.Client{
		Transport: &authenticatedTransport{
			base:       http.DefaultTransport,
			ts:         tkSource,
			md:         addMd,
			staticOpts: staticOpts,
		},
	}
	return hc, nil
}

type authenticatedTransport struct {
	base       http.RoundTripper
	ts         *cachedTokenSource
	md         *AddMetadata
	staticOpts []identity.Option
}

func (t *authenticatedTransport) RoundTrip(req *http.Request) (*http.Response, error) {
	tk, err := t.ts.Token(req.Context())
	if err != nil {
		return nil, err
	}
	options := append([]identity.Option{identity.WithUserJWT(tk)}, t.staticOpts...)
	if err := identity.ToRequest(req, options...); err != nil {
		return nil, err
	}

	for k, v := range t.md.metadata {
		if k == "" || v == "" {
			continue
		}
		req.Header.Set(k, v)
	}
	for _, c := range t.md.cookies {
		if c != nil {
			req.AddCookie(c)
		}
	}
	return t.base.RoundTrip(req)
}

func newOrLoadTokenSource(ctx context.Context, optsFuncs ...ConnectionOptsFunc) (*ConnectionOpts, *cachedTokenSource, *AddMetadata, []identity.Option, error) {
	opts := ConnectionOpts{}
	for _, f := range optsFuncs {
		f(&opts)
	}
	if opts.project == "" && opts.org == "" && opts.env == "" && opts.address == "" {
		return nil, nil, nil, nil, fmt.Errorf("%w: at least one of project, org, env, or address must be set", ErrCredentialsRequired)
	}
	if opts.cluster != "" {
		opts.cluster = vmalias.ResolvePrint(opts.cluster, "")
	}

	errDetails := &ErrorDetails{
		Opts: &opts,
	}

	ak, err := loadAPIKey(&opts)
	if err != nil {
		errDetails.Message = "unable to load API key"
		errDetails.Help = "Please run `inctl auth login` and follow the instructions."
		return nil, nil, nil, nil, errors.Join(err, errDetails)
	}

	// The environment is either passed via options by the caller,
	// or derived from the project or target domain.
	// The environment is important because the ID tokens issued by the
	// accounts service are tied to a specific environment.
	env := resolveEnv(&opts)
	errDetails.Env = env

	tkSource, err := newTokenSource(env, ak)
	if err != nil {
		errDetails.Message = "unable to create API key token source"
		return nil, nil, nil, nil, errors.Join(err, errDetails)
	}

	tk, err := tkSource.Token(ctx)
	if err != nil {
		errDetails.Message = "unable to retrieve token"
		errDetails.Help = "This often indicates that your API key is expired or got invalidated. Please run `inctl auth login` and follow the instructions."
		return nil, nil, nil, nil, errors.Join(err, errDetails)
	}
	// if requested, return the identity of the authenticated user
	if opts.onIdentity != nil {
		u, err := identity.UserFromJWT(tk)
		if err != nil {
			return nil, nil, nil, nil, fmt.Errorf("failed to get identity from context: %w", err)
		}
		opts.onIdentity(u)
	}
	md := &AddMetadata{
		cookies:  []*http.Cookie{},
		metadata: map[string]string{},
	}
	if opts.cluster != "" {
		md.metadata["x-server-name"] = opts.cluster
	}
	var staticOpts []identity.Option
	if opts.org != "" {
		staticOpts = append(staticOpts, identity.WithOrg(opts.org))
	}
	return &opts, tkSource, md, staticOpts, nil
}

func newConnection(ctx context.Context, opts *ConnectionOpts, tkSource *cachedTokenSource, md *AddMetadata, staticOpts []identity.Option) (*grpc.ClientConn, error) {
	grpcOpts := []grpc.DialOption{
		grpc.WithPerRPCCredentials(&perRPCCreds{ts: tkSource, md: md, staticOpts: staticOpts}),
		grpc.WithStatsHandler(new(ocgrpc.ClientHandler)),
		grpc.WithTransportCredentials(credentials.NewTLS(&tls.Config{})),
	}
	if !opts.disableRetries {
		grpcOpts = append(grpcOpts, grpc.WithDefaultServiceConfig(defaultRetryPolicy))
	}

	var addr string
	switch {
	case opts.address != "":
		addr = formatGRPCAddress(opts.address)
	case opts.targetProject != "":
		addr = fmt.Sprintf("dns:///%s:443", ComputeDomain(opts.targetProject))
	case opts.project != "":
		addr = fmt.Sprintf("dns:///%s:443", ComputeDomain(opts.project))
	default:
		return nil, fmt.Errorf("either address, targetProject, or project must be set")
	}

	grpcOpts = append(grpcOpts, opts.opts...)

	return grpc.NewClient(addr, grpcOpts...)
}

func resolveEnv(opts *ConnectionOpts) string {
	return DefaultStore.ResolveEnv(opts.env, opts.org, cmp.Or(opts.targetProject, opts.project))
}

func formatGRPCAddress(addr string) string {
	if strings.Contains(addr, "://") && !strings.HasPrefix(addr, "dns:///") {
		return addr
	}
	hostPort := strings.TrimPrefix(addr, "dns:///")
	if _, _, err := net.SplitHostPort(hostPort); err != nil {
		hostPort = net.JoinHostPort(hostPort, "443")
	}
	return "dns:///" + hostPort
}

// loadAPIKey loads the API key to use for the connection.
// If WithAPIKey was set, it will be used. Otherwise, the API key will be loaded from the
// configuration store for the given environment, project, or organization.
func loadAPIKey(opts *ConnectionOpts) (string, error) {
	if opts.apiKey != "" {
		return opts.apiKey, nil
	}
	if opts.org != "" && opts.project == "" {
		if orgInfo, err := DefaultStore.ReadOrgInfo(opts.org); err == nil {
			opts.project = orgInfo.Project
		} else if _, p, ok := strings.Cut(opts.org, "@"); ok && p != "" {
			opts.project = p
		}
	}

	// Prioritize loading the configuration for the resolved environment. If there's
	// no config for this environment, fall back to the project's configuration.
	// TODO: (b/530456416) remove fallback to project
	cfg, err := DefaultStore.GetEnvConfiguration(resolveEnv(opts))
	if errors.Is(err, os.ErrNotExist) && opts.project != "" {
		cfg, err = DefaultStore.GetProjectConfiguration(opts.project)
	}

	if err != nil {
		return "", fmt.Errorf("failed to load API key configuration: %w", err)
	}
	creds, err := cfg.GetDefaultCredentials()
	if err != nil {
		return "", fmt.Errorf("failed to get default credentials: %w", err)
	}
	return creds.APIKey, nil
}

// newTokenSource creates a new API key token source for the given API key and environment.
// The token source will add the given metadata to the request.
func newTokenSource(env, key string) (*cachedTokenSource, error) {
	// This is portal and not accounts because we are using the grpc-http gateway for token requests.
	fsAddr := PortalDomain(env)
	if fsAddr == "" {
		return nil, fmt.Errorf("unknown environment %q", env)
	}
	factory := getSharedTokenSourceFactory()
	tsc, err := factory.LoadOrNew(fsAddr, key)
	if err != nil {
		return nil, fmt.Errorf("cannot create token exchange: %w", err)
	}
	return tsc, nil
}
