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

// Package imagetransfer contains a Transferer interface and implementation
// that reads and writes images to a container registry.
package imagetransfer

import (
	"context"
	"fmt"
	"net/http"
	"strings"

	backoff "github.com/cenkalti/backoff/v4"
	"github.com/google/go-containerregistry/pkg/authn"
	"github.com/google/go-containerregistry/pkg/name"
	containerregistry "github.com/google/go-containerregistry/pkg/v1"
	"github.com/google/go-containerregistry/pkg/v1/google"
	"github.com/google/go-containerregistry/pkg/v1/remote"
	"github.com/google/go-containerregistry/pkg/v1/remote/transport"
	"github.com/pkg/errors"

	ipb "intrinsic/kubernetes/workcell_spec/proto/image_go_proto"
)

// Number of times to try uploading a container image if we get retriable errors.
const remoteWriteTries = 5

// Transferer provides methods to read and write images to a container registry.
type Transferer interface {
	Write(ctx context.Context, imageName string, tag string, img containerregistry.Image) (*ipb.Image, error)
}

// Option configures a Transferer returned by RemoteTransferer.
type Option func(*remoteImage)

type remoteImage struct {
	registry         string
	auth             authn.Authenticator
	imageUser        string // copied into returned images; only WithBasicAuth sets it
	imagePwd         string
	fallbackKeychain bool
	transport        http.RoundTripper
}

// WithBasicAuth authenticates with a user name and password and also stores them in every
// returned image, because deployments use them as the image pull secret. It does nothing if
// user or pwd is empty, so callers can pass flag values through unchanged.
func WithBasicAuth(user, pwd string) Option {
	return func(r *remoteImage) {
		if user == "" || pwd == "" {
			return
		}
		r.auth = authn.FromConfig(authn.AuthConfig{Username: user, Password: pwd})
		r.imageUser, r.imagePwd = user, pwd
	}
}

// WithAuth authenticates every registry request with auth. Unlike WithBasicAuth it never stores
// credentials in the returned image, so short-lived tokens are not kept with the image
// reference. A nil auth counts as no authentication option.
func WithAuth(auth authn.Authenticator) Option {
	return func(r *remoteImage) {
		r.auth = auth
		r.imageUser, r.imagePwd = "", ""
	}
}

// WithFallbackKeychainAuth uses the Google keychain when no other authentication option is set.
// The keychain serves GCR and Artifact Registry hosts only; other hosts get anonymous requests.
func WithFallbackKeychainAuth() Option {
	return func(r *remoteImage) { r.fallbackKeychain = true }
}

// WithTransport sets the HTTP transport for registry requests. A nil transport keeps the default.
func WithTransport(tr http.RoundTripper) Option {
	return func(r *remoteImage) { r.transport = tr }
}

// Write pushes an image to a container registry.
func (r remoteImage) Write(ctx context.Context, imageName string, tag string, img containerregistry.Image) (*ipb.Image, error) {
	dst := fmt.Sprintf("%s/%s:%s", r.registry, imageName, tag)
	ref, err := name.NewTag(dst)
	if err != nil {
		return nil, errors.Wrapf(err, "name.NewTag(%q)", dst)
	}

	opts := r.remoteOptions(ctx)
	b := backoff.WithMaxRetries(backoff.NewExponentialBackOff(), remoteWriteTries)
	if err := backoff.Retry(func() error {
		err := remote.Write(ref, img, opts...)
		if err, ok := err.(*transport.Error); ok && err.StatusCode >= 500 {
			// Retry server errors like 504 Gateway Timeout.
			return err
		}
		if err != nil {
			// TODO - https://github.com/golang/go/issues/74578: use errors.As()
			if strings.Contains(err.Error(), "server sent GOAWAY and closed the connection") {
				return err
			}
			return backoff.Permanent(err)
		}
		return nil
	}, b); err != nil {
		return nil, errors.Wrapf(err, "remote.Write to %q", ref)
	}

	digest, err := img.Digest()
	if err != nil {
		return nil, errors.Wrap(err, "getting image digest")
	}

	return &ipb.Image{
		Registry:     r.registry,
		Name:         imageName,
		Tag:          "@" + digest.String(),
		AuthUser:     r.imageUser,
		AuthPassword: r.imagePwd,
	}, nil
}

// remoteOptions builds a new slice on every call so that concurrent writes through one
// transferer never share a backing array.
func (r remoteImage) remoteOptions(ctx context.Context) []remote.Option {
	opts := []remote.Option{remote.WithContext(ctx)}
	switch {
	case r.auth != nil:
		opts = append(opts, remote.WithAuth(r.auth))
	case r.fallbackKeychain:
		// remote.Write rejects an authenticator and a keychain together.
		opts = append(opts, remote.WithAuthFromKeychain(google.Keychain))
	}
	if r.transport != nil {
		opts = append(opts, remote.WithTransport(r.transport))
	}
	return opts
}

// RemoteTransferer returns a Transferer that pushes to registry. Without an authentication
// option, requests are anonymous.
func RemoteTransferer(registry string, opts ...Option) Transferer {
	r := remoteImage{registry: registry}
	for _, opt := range opts {
		opt(&r)
	}
	return r
}

// NoOpTransferer does nothing and returns a success when called.
type NoOpTransferer struct {
	RegistryURI string
}

func (n NoOpTransferer) Write(ctx context.Context, name, tag string, img containerregistry.Image) (*ipb.Image, error) {
	digest, err := img.Digest()
	if err != nil {
		return nil, fmt.Errorf("could not get digest: %w", err)
	}
	registry := n.RegistryURI
	if registry == "" {
		registry = "fake.io"
	}
	return &ipb.Image{
		Registry: registry,
		Name:     name,
		Tag:      "@" + digest.String(),
	}, nil
}
