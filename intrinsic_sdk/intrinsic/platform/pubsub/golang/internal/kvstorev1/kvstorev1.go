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

// Package kvstorev1 defines the internal pure-Go transport seam between
// intrinsic/platform/pubsub/golang/kvstore/v1, the CGo pubsub.Handle backend,
// and the pure-Go fakekvstore test backend.
package kvstorev1

import (
	"context"
	"errors"
	"fmt"
	"strings"

	v0kvstore "intrinsic/platform/pubsub/golang/kvstore"

	anypb "google.golang.org/protobuf/types/known/anypb"
)

const (
	// LocalStorePrefix is the default Zenoh prefix for workcell-local KVStore keys.
	LocalStorePrefix = "kv_store"

	// ReplicationStorePrefix is the Zenoh root prefix for replicated KVStore buckets.
	ReplicationStorePrefix = "kv_store_repl"

	// GlobalReplicationNamespace is the org-wide namespace under ReplicationStorePrefix.
	GlobalReplicationNamespace = "global"

	// WorkcellInfoKey is the local KVStore key storing WorkcellInfo metadata.
	WorkcellInfoKey = "workcell_info"
)

var (
	// ErrInvalidArgument indicates an invalid key, key expression, store target,
	// argument, or Protobuf type mismatch.
	ErrInvalidArgument = errors.New("invalid argument")
)

// VerificationMode selects the read-back strategy for verified writes.
type VerificationMode int

const (
	// HighConsistency waits for read-back bytes to match and aborts on concurrent
	// conflicting writes.
	HighConsistency VerificationMode = 0

	// FirstReply returns as soon as any Protobuf reply is read back.
	FirstReply VerificationMode = 1
)

// SetOptions carries internal per-write behavior into Backend.SetAny.
// The zero value ({Verified: false, Mode: HighConsistency}) represents a
// fire-and-forget unverified write.
type SetOptions struct {
	// Verified requests read-back verification of the write.
	Verified bool
	// Mode selects the read-back strategy. It is only consulted when Verified
	// is true; backends ignore it for unverified writes (and fakekvstore
	// ignores SetOptions).
	Mode VerificationMode
}

// Subscription is the backend handle owned by a v1 kvstore.Subscription.
//
// Close unsubscribes and releases transport resources. Once Close returns nil,
// no further callback is invoked and callbacks that were in flight on other
// goroutines have returned. Close must be idempotent and safe for concurrent
// use.
//
// Close can deadlock when called synchronously from a subscription callback:
//   - Do not call Close synchronously from a callback of the same Subscription
//     or any Subscription currently executing on the call stack (fakekvstore
//     always deadlocks waiting on itself; the real Zenoh backend deadlocks
//     when two callback threads enter the same subscription and both call
//     Close). Use `go sub.Close()` without waiting for it in the callback.
//   - Avoid synchronous Close on other Subscriptions from callbacks as well:
//     concurrent mutual sibling closes deadlock on both backends, and
//     cross-keyexpr closes run z_undeclare_subscriber on the Zenoh callback
//     thread.
type Subscription interface {
	Close() error
}

// Backend is the low-level transport seam behind a v1 kvstore.Store.
// All keys and key expressions passed to Backend methods are validated and
// unprefixed; Backend returns unprefixed keys.
// Methods are named *Any (not *Proto) because Backend carries packed
// *anypb.Any values; typed proto.Message packing and unpacking live on
// kvstore.Store above this boundary.
type Backend interface {
	StorePrefix() string
	SetAny(ctx context.Context, key string, value *anypb.Any, opts SetOptions) error
	GetAny(ctx context.Context, key string) (*anypb.Any, error)
	GetAllAny(ctx context.Context, keyExpr string) (map[string]*anypb.Any, error)
	ListKeys(ctx context.Context, keyExpr string) ([]string, error)
	Delete(ctx context.Context, key string) error
	DeleteMatching(ctx context.Context, keyExpr string) error
	SubscribeAny(keyExpr string, onPut func(key string, val *anypb.Any), onDelete func(key string)) (Subscription, error)
}

// Opener is implemented by *pubsub.Handle and *fakekvstore.Fake so callers can
// pass either directly into kvstore.Open without pulling CGo into pure-Go
// packages or unit tests.
type Opener interface {
	OpenKVStoreV1(ctx context.Context, storePrefix string) (Backend, error)
	ResolveWorkcellNameV1(ctx context.Context) (string, error)
}

// StripStorePrefix strips "<storePrefix>/" from fullKey and returns ("", false)
// if storePrefix is empty or no non-empty unprefixed key remains.
func StripStorePrefix(fullKey, storePrefix string) (string, bool) {
	if storePrefix == "" || len(fullKey) <= len(storePrefix)+1 || !strings.HasPrefix(fullKey, storePrefix) || fullKey[len(storePrefix)] != '/' {
		return "", false
	}
	return fullKey[len(storePrefix)+1:], true
}

// CheckContext converts a canceled or expired context into a wrapped v1 error.
func CheckContext(ctx context.Context, op, key string) error {
	if ctx == nil {
		return nil
	}
	err := ctx.Err()
	if err == nil {
		return nil
	}
	if errors.Is(err, context.DeadlineExceeded) {
		return fmt.Errorf("%s %q timed out: %w: %w", op, key, v0kvstore.ErrDeadlineExceeded, context.DeadlineExceeded)
	}
	return fmt.Errorf("%s %q canceled: %w", op, key, err)
}

// NormalizeDeadlineErr ensures any deadline error matches both
// kvstore.ErrDeadlineExceeded and context.DeadlineExceeded.
func NormalizeDeadlineErr(err error) error {
	if err == nil {
		return nil
	}
	isKVDeadline := errors.Is(err, v0kvstore.ErrDeadlineExceeded)
	isCtxDeadline := errors.Is(err, context.DeadlineExceeded)
	switch {
	case isKVDeadline && !isCtxDeadline:
		return fmt.Errorf("%w: %w", err, context.DeadlineExceeded)
	case isCtxDeadline && !isKVDeadline:
		return fmt.Errorf("%w: %w", err, v0kvstore.ErrDeadlineExceeded)
	default:
		return err
	}
}

// matchesKeyExprSegment reports whether segment matches a single Zenoh keyexpr
// segment (`*`, `$*`, or literal text with `$*` subsegment wildcards).
func matchesKeyExprSegment(pattern, segment string) bool {
	if pattern == "*" || pattern == "$*" {
		return true
	}
	if !strings.Contains(pattern, "$*") {
		return pattern == segment
	}
	parts := strings.Split(pattern, "$*")
	prefix := parts[0]
	suffix := parts[len(parts)-1]
	if len(segment) < len(prefix)+len(suffix) || !strings.HasPrefix(segment, prefix) || !strings.HasSuffix(segment, suffix) {
		return false
	}
	pos := len(prefix)
	end := len(segment) - len(suffix)
	for _, part := range parts[1 : len(parts)-1] {
		if part == "" {
			continue
		}
		idx := strings.Index(segment[pos:end], part)
		if idx < 0 {
			return false
		}
		pos += idx + len(part)
	}
	return true
}

// MatchesKeyExprSegments reports whether pre-split concrete keySegs matches
// pre-split Zenoh patternSegs (supporting `*`, `$*`, and `**`).
func MatchesKeyExprSegments(patternSegs, keySegs []string) bool {
	pIdx, kIdx := 0, 0
	wildcardP, wildcardK := -1, 0
	for kIdx < len(keySegs) {
		switch {
		case pIdx < len(patternSegs) && patternSegs[pIdx] == "**":
			wildcardP = pIdx
			wildcardK = kIdx
			pIdx++
		case pIdx < len(patternSegs) && matchesKeyExprSegment(patternSegs[pIdx], keySegs[kIdx]):
			pIdx++
			kIdx++
		case wildcardP != -1:
			wildcardK++
			kIdx = wildcardK
			pIdx = wildcardP + 1
		default:
			return false
		}
	}
	for pIdx < len(patternSegs) && patternSegs[pIdx] == "**" {
		pIdx++
	}
	return pIdx == len(patternSegs)
}

// MatchesKeyExpr reports whether concrete key matches Zenoh key expression pattern.
func MatchesKeyExpr(pattern, key string) bool {
	return MatchesKeyExprSegments(strings.Split(pattern, "/"), strings.Split(key, "/"))
}

func segmentPatternsIntersect(a, b string) bool {
	if a == "*" || a == "$*" || b == "*" || b == "$*" {
		return true
	}
	aHasWild := strings.Contains(a, "$*")
	bHasWild := strings.Contains(b, "$*")
	if !aHasWild && !bHasWild {
		return a == b
	}
	if !bHasWild {
		return matchesKeyExprSegment(a, b)
	}
	if !aHasWild {
		return matchesKeyExprSegment(b, a)
	}
	aPrefix := a[:strings.Index(a, "$*")]
	bPrefix := b[:strings.Index(b, "$*")]
	aSuffix := a[strings.LastIndex(a, "$*")+2:]
	bSuffix := b[strings.LastIndex(b, "$*")+2:]
	prefixesOK := strings.HasPrefix(aPrefix, bPrefix) || strings.HasPrefix(bPrefix, aPrefix)
	suffixesOK := strings.HasSuffix(aSuffix, bSuffix) || strings.HasSuffix(bSuffix, aSuffix)
	return prefixesOK && suffixesOK
}

// KeyExprSegmentsIntersect reports whether two pre-split Zenoh key expressions
// share at least one concrete key, supporting `*`, `$*`, and `**` on either side.
func KeyExprSegmentsIntersect(aSegs, bSegs []string) bool {
	n, m := len(aSegs), len(bSegs)
	prev := make([]bool, m+1)
	curr := make([]bool, m+1)
	prev[0] = true
	for j := 1; j <= m && bSegs[j-1] == "**"; j++ {
		prev[j] = true
	}
	for i := 1; i <= n; i++ {
		clear(curr)
		if aSegs[i-1] == "**" {
			curr[0] = prev[0]
		}
		for j := 1; j <= m; j++ {
			if aSegs[i-1] == "**" || bSegs[j-1] == "**" {
				curr[j] = prev[j] || curr[j-1]
			} else {
				curr[j] = prev[j-1] && segmentPatternsIntersect(aSegs[i-1], bSegs[j-1])
			}
		}
		prev, curr = curr, prev
	}
	return prev[m]
}
