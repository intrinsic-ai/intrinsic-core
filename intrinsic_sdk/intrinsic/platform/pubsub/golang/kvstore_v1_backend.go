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

package pubsub

import (
	"context"
	"errors"
	"fmt"
	"sync"
	"time"

	"intrinsic/platform/pubsub/golang/internal/kvstorev1"
	"intrinsic/platform/pubsub/golang/kvstore"

	log "github.com/golang/glog"
	"google.golang.org/protobuf/proto"

	workcellinfopb "intrinsic/platform/common/proto/workcell_info_go_proto"

	anypb "google.golang.org/protobuf/types/known/anypb"
)

const (
	v1WorkcellLookupMaxPollTimeout = 10 * time.Second
	v1WorkcellLookupRetryInterval  = 100 * time.Millisecond
	v1ZenohQueryTimeoutPadding     = 250 * time.Millisecond
)

var _ kvstorev1.Opener = (*Handle)(nil)

// OpenKVStoreV1 satisfies intrinsic/platform/pubsub/golang/kvstore/v1.Opener.
// Callers should use kvstore.Open(ctx, ps, target) instead of calling this
// method directly.
func (ps *Handle) OpenKVStoreV1(ctx context.Context, storePrefix string) (kvstorev1.Backend, error) {
	if ps == nil || ps.zenohHandle == nil {
		return nil, fmt.Errorf("pubsub handle is nil or uninitialized: %w", kvstorev1.ErrInvalidArgument)
	}
	if err := kvstorev1.CheckContext(ctx, "open", storePrefix); err != nil {
		return nil, err
	}
	return &kvStoreV1Backend{
		kv:          &kvStoreHandle{ps: ps, zenohHandle: ps.zenohHandle, keyPrefix: storePrefix},
		storePrefix: storePrefix,
	}, nil
}

func computeWorkcellPollTimeout(ctx context.Context) (time.Duration, error) {
	deadline, ok := ctx.Deadline()
	if !ok {
		return v1WorkcellLookupMaxPollTimeout, nil
	}
	remaining := time.Until(deadline)
	if remaining <= 0 {
		return 0, fmt.Errorf("timed out waiting for workcell info: %w: %w", kvstore.ErrDeadlineExceeded, context.DeadlineExceeded)
	}
	return min(v1WorkcellLookupMaxPollTimeout, remaining), nil
}

func decodeWorkcellInfo(prefixedInfoKey string, msg encodedMessage) (string, error) {
	anyVal, err := decodeProtoAny(prefixedInfoKey, msg)
	if err != nil {
		if !errors.Is(err, kvstore.ErrWrongEncoding) {
			return "", fmt.Errorf("failed to unmarshal workcell info: %w: %w", kvstorev1.ErrInvalidArgument, err)
		}
		return "", err
	}
	info := &workcellinfopb.WorkcellInfo{}
	if err := anyVal.UnmarshalTo(info); err != nil {
		return "", fmt.Errorf("failed to unpack workcell info: %w: %w", kvstorev1.ErrInvalidArgument, err)
	}
	return info.GetWorkcellName(), nil
}

func isRetryableWorkcellLookupErr(err error) bool {
	return errors.Is(err, kvstore.ErrNotFound) ||
		errors.Is(err, kvstore.ErrDeadlineExceeded) ||
		errors.Is(err, context.DeadlineExceeded)
}

func waitWorkcellRetry(ctx context.Context) error {
	timer := time.NewTimer(v1WorkcellLookupRetryInterval)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return kvstorev1.CheckContext(ctx, "workcell lookup", workcellInfoKey)
	case <-timer.C:
		return nil
	}
}

// ResolveWorkcellNameV1 satisfies intrinsic/platform/pubsub/golang/kvstore/v1.Opener
// by polling local kv_store/workcell_info within ctx's deadline.
func (ps *Handle) ResolveWorkcellNameV1(ctx context.Context) (string, error) {
	if ps == nil || ps.zenohHandle == nil {
		return "", fmt.Errorf("pubsub handle is nil or uninitialized: %w", kvstorev1.ErrInvalidArgument)
	}
	if ctx == nil {
		ctx = context.Background()
	}
	localKV := &kvStoreHandle{ps: ps, zenohHandle: ps.zenohHandle, keyPrefix: defaultKeyPrefix}
	prefixedInfoKey := defaultKeyPrefix + "/" + workcellInfoKey

	for {
		if err := kvstorev1.CheckContext(ctx, "workcell lookup", workcellInfoKey); err != nil {
			return "", err
		}
		pollTimeout, err := computeWorkcellPollTimeout(ctx)
		if err != nil {
			return "", err
		}
		msg, err := localKV.getEncodedMessage(ctx, prefixedInfoKey, &pollTimeout, false)
		if err == nil {
			return decodeWorkcellInfo(prefixedInfoKey, msg)
		}
		if !isRetryableWorkcellLookupErr(err) {
			return "", err
		}
		if err := waitWorkcellRetry(ctx); err != nil {
			return "", err
		}
	}
}

type kvStoreV1Backend struct {
	kv          *kvStoreHandle
	storePrefix string
}

func (b *kvStoreV1Backend) StorePrefix() string {
	return b.storePrefix
}

func (b *kvStoreV1Backend) SetAny(ctx context.Context, key string, value *anypb.Any, opts kvstorev1.SetOptions) error {
	if opts.Verified {
		var v0Mode kvstore.VerificationMode
		switch opts.Mode {
		case kvstorev1.HighConsistency:
			v0Mode = kvstore.HighConsistency
		case kvstorev1.FirstReply:
			v0Mode = kvstore.FirstReply
		default:
			return fmt.Errorf("unsupported verification mode %v: %w", opts.Mode, kvstorev1.ErrInvalidArgument)
		}
		// v1 key validation is a strict subset of V0 ValidZenohKey, so delegating
		// to b.kv never rejects a key accepted by kvstore/v1.
		return b.kv.SetAnyWithVerification(ctx, key, value, kvstore.WithVerificationMode(v0Mode))
	}
	prefixedKey := b.storePrefix + "/" + key
	log.Infof("KVStore v1 Set for key: %s", prefixedKey)
	valueBytes, err := marshalAnyWithSizeWarning(key, value)
	if err != nil {
		return err
	}
	return b.kv.zenohHandle.ImwSet(prefixedKey, valueBytes)
}

func (b *kvStoreV1Backend) GetAny(ctx context.Context, key string) (*anypb.Any, error) {
	prefixedKey := b.storePrefix + "/" + key
	log.Infof("KVStore v1 Get for key: %s", prefixedKey)
	msg, err := b.kv.getEncodedMessage(ctx, prefixedKey, nil, false)
	if err != nil {
		return nil, err
	}
	return decodeProtoAny(key, msg)
}

type v1QueryOpts struct {
	opName          string
	keysOnly        bool
	includeNonProto bool
}

func (b *kvStoreV1Backend) forEachQueryReply(
	ctx context.Context,
	keyExpr string,
	opts v1QueryOpts,
	handle func(unprefixed, fullKey string, payload []byte),
) error {
	var mu sync.Mutex
	var finished bool
	onMsg := func(fullKey string, payload []byte, _ imwEncoding) {
		unprefixed, ok := kvstorev1.StripStorePrefix(fullKey, b.storePrefix)
		if !ok {
			log.Warningf("Skipping KVStore v1 %s key without expected prefix %q: %q", opts.opName, b.storePrefix+"/", fullKey)
			return
		}
		mu.Lock()
		if !finished {
			handle(unprefixed, fullKey, payload)
		}
		mu.Unlock()
	}
	err := b.runSyncQuery(ctx, keyExpr, onMsg, opts)
	mu.Lock()
	finished = true
	mu.Unlock()
	return err
}

func (b *kvStoreV1Backend) GetAllAny(ctx context.Context, keyExpr string) (map[string]*anypb.Any, error) {
	out := make(map[string]*anypb.Any)
	err := b.forEachQueryReply(ctx, keyExpr, v1QueryOpts{opName: "GetAllAny"}, func(unprefixed, fullKey string, payload []byte) {
		val := &anypb.Any{}
		if err := proto.Unmarshal(payload, val); err != nil {
			log.Errorf("Failed to unmarshal KVStore v1 value for %q: %v", fullKey, err)
			return
		}
		out[unprefixed] = val
	})
	if err != nil {
		return nil, err
	}
	return out, nil
}

func (b *kvStoreV1Backend) ListKeys(ctx context.Context, keyExpr string) ([]string, error) {
	var out []string
	err := b.forEachQueryReply(ctx, keyExpr, v1QueryOpts{opName: "ListKeys", keysOnly: true, includeNonProto: true}, func(unprefixed, _ string, _ []byte) {
		out = append(out, unprefixed)
	})
	if err != nil {
		return nil, err
	}
	return out, nil
}

func (b *kvStoreV1Backend) runSyncQuery(
	ctx context.Context,
	keyExpr string,
	onMsg func(fullKey string, payload []byte, encoding imwEncoding),
	opts v1QueryOpts,
) error {
	if err := kvstorev1.CheckContext(ctx, "query", keyExpr); err != nil {
		return err
	}
	var effectiveTimeout *time.Duration
	if deadline, ok := ctx.Deadline(); ok {
		// Pad C-level Zenoh timeout so Go's ctx.Done() is the sole timeout
		// authority and Zenoh never fires onDone early with truncated results.
		cTimeout := max(time.Until(deadline), 0) + v1ZenohQueryTimeoutPadding
		effectiveTimeout = &cTimeout
	}

	prefixedExpr := b.storePrefix + "/" + keyExpr
	doneCh := make(chan struct{})
	var doneOnce sync.Once
	onDone := func(string) {
		doneOnce.Do(func() { close(doneCh) })
	}

	// queryMessages returns immediately for remote queries; replies and onDone
	// arrive on Zenoh threads so select enforces ctx.Done(). Only same-session
	// queryables invoke onMsg/onDone inline before returning, which is safe here
	// because onMsg is internal-only and onDone is a non-blocking sync.Once
	// close. Staying synchronous (matching C++ KeyValueStore and Go V0
	// GetAll/ListAllKeys) guarantees the CGo queryMessages/z_get call never
	// outlives runSyncQuery or races IMWZenoh::destroy_session() during session
	// teardown.
	query, err := b.kv.queryMessages(prefixedExpr, onMsg, onDone, queryOptions{
		timeout:                    effectiveTimeout,
		keysOnly:                   opts.keysOnly,
		includeNonProtobufMetadata: opts.includeNonProto,
	})
	if err != nil {
		return err
	}
	defer query.Close()

	select {
	case <-doneCh:
		// If ctx already expired right as onDone arrived, prefer reporting the
		// deadline error rather than potentially truncated results.
		if ctxErr := kvstorev1.CheckContext(ctx, "query", keyExpr); ctxErr != nil {
			return ctxErr
		}
		return nil
	case <-ctx.Done():
		return kvstorev1.CheckContext(ctx, "query", keyExpr)
	}
}

func (b *kvStoreV1Backend) Delete(_ context.Context, key string) error {
	// v1 key/keyexpr validation is a strict subset of V0 ValidZenohKeyexpr.
	return b.kv.Delete(key)
}

func (b *kvStoreV1Backend) DeleteMatching(_ context.Context, keyExpr string) error {
	return b.kv.Delete(keyExpr)
}

func (b *kvStoreV1Backend) SubscribeAny(
	keyExpr string,
	onPut func(key string, val *anypb.Any),
	onDelete func(key string),
) (kvstorev1.Subscription, error) {
	prefixedExpr := b.storePrefix + "/" + keyExpr
	prefix := b.storePrefix

	sub, err := b.kv.ps.createMessageSubscription(
		keyExpr,
		prefixedExpr,
		"HighReliability",
		func(_ *subscriptionHandle, fullKey string, bytes []byte, isDelete bool) {
			unprefixed, ok := kvstorev1.StripStorePrefix(fullKey, prefix)
			if !ok {
				log.Warningf("Dropping KVStore v1 subscription event without expected prefix %q: %q", prefix+"/", fullKey)
				return
			}
			if isDelete {
				if onDelete != nil {
					onDelete(unprefixed)
				}
				return
			}
			anyVal := &anypb.Any{}
			if err := proto.Unmarshal(bytes, anyVal); err != nil {
				log.Errorf("Failed to unmarshal KVStore v1 subscription payload for %q: %v", fullKey, err)
				return
			}
			if onPut != nil {
				onPut(unprefixed, anyVal)
			}
		},
	)
	if err != nil {
		return nil, err
	}
	return &kvStoreV1Subscription{sub: sub}, nil
}

type kvStoreV1Subscription struct {
	mu  sync.Mutex
	sub *subscriptionHandle
}

func (s *kvStoreV1Subscription) Close() error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.sub == nil {
		return nil
	}
	if err := s.sub.zenohHandle.ImwDestroyMessageSubscription(s.sub.fullTopicName, s.sub.messageSubscriptionContext); err != nil {
		// Do not delete subHandle if C teardown failed so late callbacks cannot
		// crash on an invalidated cgo.Handle.
		return err
	}
	s.sub.messageSubscriptionContext = nil
	s.sub.subHandle.Delete()
	s.sub = nil
	return nil
}
