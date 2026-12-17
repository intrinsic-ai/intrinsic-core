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

// Package processor provides core logic for artifact processing.
package processor

import (
	"context"
	"fmt"
	"path"
	"strings"

	"intrinsic/assets/referenceddata"
	"intrinsic/longrunning/go/operations"

	log "github.com/golang/glog"
	"github.com/pborman/uuid"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	caspb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"

	lropb "cloud.google.com/go/longrunning/autogen/longrunningpb"
)

const (
	operationsPrefix = "operations/artifacts-v1/"
)

// MakeResponse creates the response proto that the Processor sets on its operation once finished.
type MakeResponse func(*referenceddata.ReferencedData) proto.Message

// Config configures the [Processor].
type Config struct {
	// CASClient is a client for this project's CAS service.
	CASClient caspb.ContentAddressableStorageServiceClient
	// IgnoreMissingCASReferences specifies whether to ignore missing CAS data referenced by artifacts.
	IgnoreMissingCASReferences bool
}

// Processor processes artifacts for inclusion in an Asset.
type Processor struct {
	cfg *Config
}

// New creates a new [Processor].
func New(cfg *Config) (*Processor, error) {
	if cfg == nil {
		return nil, fmt.Errorf("cfg is required")
	}
	if cfg.CASClient == nil {
		return nil, fmt.Errorf("CASClient is required")
	}
	return &Processor{
		cfg: cfg,
	}, nil
}

// Process processes artifacts for inclusion in an Asset.
//
// It processes the specified reference (which must be either inlined or a CAS reference),
// and returns a completed operation whose response is set using the provided MakeResponse function.
func (p *Processor) Process(ctx context.Context, ref *referenceddata.ReferencedData, makeResponse MakeResponse) (*operations.Operation, error) {
	// Ensure that the digest for CAS references is present and valid.
	if ref.Type() == referenceddata.CASReferenceType {
		refHash := ref.Reference()[9:]
		if ref.Digest() != "" || len(refHash) == 128 {
			if err := setDigest(ref, "sha512:", refHash); err != nil {
				return nil, err
			}
		}
	}

	op := operations.New(&lropb.Operation{
		Name: path.Join(operationsPrefix, "process", uuid.New()),
	})

	switch rt := ref.Type(); rt {
	case referenceddata.CASReferenceType:
		if err := p.processCASReference(ctx, ref); err != nil {
			return nil, err
		}
	case referenceddata.InlinedReferenceType:
		// Inlined data must have been populated.
		if err := p.processInlinedData(ref); err != nil {
			return nil, err
		}
	case referenceddata.FileReferenceType:
		return nil, status.Errorf(codes.InvalidArgument, "file references are not supported; please upload the file first")
	default:
		return nil, status.Errorf(codes.InvalidArgument, "unknown reference type: %v", rt)
	}

	if err := op.SetResponse(makeResponse(ref)); err != nil {
		log.ErrorContextf(ctx, "Failed to set operation response: %v", err)
		return nil, status.Error(codes.Internal, "failed to set operation response")
	}

	return op, nil
}

func (p *Processor) processCASReference(ctx context.Context, ref *referenceddata.ReferencedData) error {
	casURI := ref.Reference()
	_, err := p.cfg.CASClient.Stat(ctx, &caspb.StatRequest{ObjectId: casURI})
	code := status.Code(err)

	if code == codes.OK {
		ref.ClearSourceProject()
		return nil
	}

	if code == codes.NotFound {
		if p.cfg.IgnoreMissingCASReferences {
			log.WarningContextf(ctx, "CAS object %q not found; ignoring missing CAS reference", casURI)
			ref.ClearSourceProject()
			return nil
		}
		return status.Errorf(codes.NotFound, "CAS object %q not found", casURI)
	}

	if ctx.Err() != nil {
		log.WarningContextf(ctx, "CAS stat for %q aborted by context: %v", casURI, err)
		return status.FromContextError(ctx.Err()).Err()
	}
	log.ErrorContextf(ctx, "Failed to stat CAS object %q: %v", casURI, err)
	switch code {
	case codes.InvalidArgument:
		return status.Error(codes.InvalidArgument, "invalid CAS object reference")
	case codes.Unavailable:
		return status.Error(codes.Unavailable, "CAS service unavailable")
	case codes.DeadlineExceeded:
		return status.Error(codes.DeadlineExceeded, "CAS lookup timed out")
	case codes.ResourceExhausted:
		return status.Error(codes.ResourceExhausted, "CAS service rate limit exceeded")
	default:
		return status.Error(codes.Internal, "failed to stat CAS object")
	}
}

func (p *Processor) processInlinedData(ref *referenceddata.ReferencedData) error {
	// Do not set digest for inlined references to maintain backward compatibility with old platforms.
	ref.SetDigest("")

	return nil
}

func setDigest(ref *referenceddata.ReferencedData, prefix string, hash string) error {
	digest := prefix + hash
	if strings.HasPrefix(ref.Digest(), prefix) && digest != ref.Digest() {
		return status.Errorf(codes.InvalidArgument, "digest mismatch: client provided %q, computed %q", ref.Digest(), digest)
	}
	if ref.Type() == referenceddata.CASReferenceType {
		refHash := ref.Reference()[9:]
		if len(refHash) == 128 && strings.HasPrefix(digest, "sha512:") && hash != refHash {
			return status.Errorf(codes.InvalidArgument, "digest mismatch: CAS reference has %q, digest has %q", refHash, hash)
		}
	}

	ref.SetDigest(digest)

	return nil
}
