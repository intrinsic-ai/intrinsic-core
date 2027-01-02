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

// Package pubsub is a wrapper around the imw library.
//
// This package exposes the same pubsub interface as defined in
// intrinsic/platform/pubsub/pubsub.h
//
// To avoid circular dependencies, we split the core functionality of the Go
// bindings into two distinct packages:
//
//	pubsub:
//	  The concrete implementation of the bindings that call into the
//	  the imw library.
//
//	pubsubinterface:
//	  The high-level interface to pubsub exposed via the concrete
//	  implementation in pubsub.
//
// When using this suite of packages, you will likely need to use this package
// (pubsub) to instantiate a pubsub instance, but pubsubinterface should
// be used for type-level constructs.
package pubsub

import (
	"bytes"
	"context"
	"errors"
	"flag"
	"fmt"
	"math"
	"runtime/cgo"
	"strings"
	"sync"
	"sync/atomic"
	"time"
	"unsafe"

	"intrinsic/platform/pubsub/golang/kvstore"
	"intrinsic/platform/pubsub/golang/pubsubinterface"

	"github.com/cenkalti/backoff/v4"
	log "github.com/golang/glog"
	"golang.org/x/time/rate"
	"google.golang.org/protobuf/proto"

	pubsubpb "intrinsic/platform/pubsub/adapters/pubsub_go_proto"
	adminsetpb "intrinsic/platform/pubsub/admin_set_grpc/v1/admin_set_go_proto"

	anypb "google.golang.org/protobuf/types/known/anypb"
	timestamppb "google.golang.org/protobuf/types/known/timestamppb"

	workcellinfopb "intrinsic/platform/common/proto/workcell_info_go_proto"

	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
)

/*
#include <stdint.h>
#include <stdlib.h>  // for C.free
#include "intrinsic/platform/pubsub/golang/pubsub_c.h"

// We forward declare functions that will be implemented below so we can take their address from Go code.
void intrinsic_ImwSubscriptionCallback(void*, void*, size_t, void*);
void intrinsic_ImwMessageSubscriptionCallback(void*, void*, size_t, int, int, uintptr_t);
void intrinsic_ImwQueryMessageStaticCallback(void*, void*, size_t, int, int, uintptr_t);
void intrinsic_ImwQueryDoneStaticCallback(void*, uintptr_t);
void intrinsic_ImwQueryableStaticCallback(void*, void*, size_t, void*, void*);
void intrinsic_ImwLivelinessSubscriptionCallback(void*, bool, void*);
void intrinsic_ImwLivelinessGetCallback(void*, void*);
void intrinsic_ImwLivelinessOnDoneCallback(void*, void*);
*/
import "C"

var (
	logDeprecatedHighConsistencyWarning = rate.Sometimes{Interval: 10 * time.Second}

	zenohRouter = flag.String(
		"zenoh_router",
		"",
		"Override the default Zenoh connection to PROTOCOL/HOSTNAME:PORT")
	adminSetProxyEndpoint = flag.String(
		"admin_set_proxy_endpoint",
		"zenoh-router.app-intrinsic-base.svc.cluster.local:8081",
		"Override the default admin set proxy URL")
)

const (
	// Default budget for verification polling when no deadline is set on ctx,
	// and frozen timeout for the deprecated Set/SetAny highConsistency=true path.
	defaultVerificationTimeout = 30 * time.Second

	// Maximum timeout for the pre-write initial read under HighConsistency mode.
	// Clamped to the caller's remaining context deadline if shorter.
	highConsistencyInitialGetTimeout = 10 * time.Second

	// Per-poll query timeout during verification polling (clamped to remaining deadline).
	verificationGetTimeout       = 5 * time.Second
	verificationRetryDelayMin    = 10 * time.Millisecond
	verificationRetryDelayMax    = 2500 * time.Millisecond
	verificationRetryDelayFactor = 5

	payloadByteSizeWarningThreshold = 25 * 1024 * 1024 // 25 MiB

	defaultKeyPrefix           = "kv_store"
	replicationKeyPrefix       = "kv_store_repl"
	workcellInfoKey            = "workcell_info"
	globalReplicationNamespace = "global"

	imwMessageKindPut    = int(C.ZENOH_HANDLE_IMW_MESSAGE_KIND_PUT)
	imwMessageKindDelete = int(C.ZENOH_HANDLE_IMW_MESSAGE_KIND_DELETE)

	imwEncodingVarintPrefixedBytes    = imwEncoding(C.ZENOH_HANDLE_IMW_ENCODING_VARINT_PREFIXED_BYTES)
	imwEncodingApplicationOctetStream = imwEncoding(C.ZENOH_HANDLE_IMW_ENCODING_APPLICATION_OCTET_STREAM)
	imwEncodingApplicationProtobuf    = imwEncoding(C.ZENOH_HANDLE_IMW_ENCODING_APPLICATION_PROTOBUF)
	imwEncodingUnknown                = imwEncoding(C.ZENOH_HANDLE_IMW_ENCODING_UNKNOWN)
)

type imwEncoding int

func isProtobufEncoding(encoding imwEncoding) bool {
	switch encoding {
	case imwEncodingApplicationProtobuf,
		imwEncodingVarintPrefixedBytes: // Legacy KVStore and HTTP REST framing (until b/585031754)
		return true
	case imwEncodingApplicationOctetStream, imwEncodingUnknown:
		return false
	default:
		return false
	}
}

// kvStroreTimingConfig contains timeouts and retry intervals
// used by the KV store.
// Those values can be overriden in tests where we have to use
// the real clock. In those tests, it may be possible to
// use smaller timeouts to reduce run time.
type kvStroreTimingConfig struct {
	defaultVerificationTimeout       time.Duration
	highConsistencyInitialGetTimeout time.Duration
	verificationGetTimeout           time.Duration
	verificationRetryDelayMin        time.Duration
	verificationRetryDelayMax        time.Duration
	verificationRetryDelayFactor     float64
}

var (
	kvStoreTiming = kvStroreTimingConfig{
		defaultVerificationTimeout:       defaultVerificationTimeout,
		highConsistencyInitialGetTimeout: highConsistencyInitialGetTimeout,
		verificationGetTimeout:           verificationGetTimeout,
		verificationRetryDelayMin:        verificationRetryDelayMin,
		verificationRetryDelayMax:        verificationRetryDelayMax,
		verificationRetryDelayFactor:     verificationRetryDelayFactor,
	}
)

// NewPubSub creates a new PubSub adapter if possible. Returns either a valid handle
// or an error, but not both. The caller is responsible for freeing up resources
// after use by calling Close() on the returned handle.
func NewPubSub() (*Handle, error) {
	zh, err := getZenohHandle()
	if err != nil {
		return nil, err
	}
	result := &Handle{
		zenohHandle: zh,
	}

	zenohConfig, err := getZenohPeerConfig()
	if err != nil {
		return nil, err
	}

	if err := result.zenohHandle.ImwInit(zenohConfig); err != nil {
		return nil, err
	}

	return result, nil
}

func addTopicPrefix(topic string) string {
	topicWithoutLeadingSlash := strings.TrimPrefix(topic, "/")
	if strings.HasPrefix(topicWithoutLeadingSlash, "interipc_ps/") {
		return topicWithoutLeadingSlash
	}
	return "in/" + topicWithoutLeadingSlash
}

func errorFromImwRet(imwRet C.int) error {
	switch imwRet {
	case 0:
		return nil
	case 1:
		return fmt.Errorf("imw returned an error")
	case 2:
		return fmt.Errorf("imw is not initialized")
	case 3:
		return fmt.Errorf("undefined")
	case 4:
		return fmt.Errorf("already exists")
	default:
		return fmt.Errorf("unknown error from imw")
	}
}

func validZenohKey(key string) error {
	return kvstore.ValidZenohKey(key)
}

// Handle represents an instance of a Fast DDS pubsub adapter, as exposed via
// the interface defined in pubsubinterface.PubSub.
type Handle struct {
	mutex     sync.Mutex
	closeOnce sync.Once

	zenohHandle zenohHandle
}

var _ pubsubinterface.PubSub = new(Handle)

// getZenohPeerConfig retrieves the Zenoh configuration.
// We explicitly read the Go flag *zenohRouter and pass it to the CGO wrapper.
// This is required because the underlying C++ code relies on Abseil flags,
// which are not parsed when running inside a Go binary.
func getZenohPeerConfig() (string, error) {
	routerOverride := *zenohRouter
	cRouterOverride := C.CString(routerOverride)
	defer C.free(unsafe.Pointer(cRouterOverride))

	cZenohConfig := C.GetZenohPeerConfigWrapper(cRouterOverride)
	defer C.free(unsafe.Pointer(cZenohConfig))
	return C.GoString(cZenohConfig), nil
}

func topicConfigToZenohQos(config pubsubinterface.TopicConfig) (string, error) {
	switch config.Qos {
	case pubsubinterface.Sensor:
		return "Sensor", nil
	case pubsubinterface.HighReliability:
		return "HighReliability", nil
	default:
		return "UNKNOWN", fmt.Errorf("unknown QOS setting %v", config.Qos)
	}
}

// NewPublisher creates a publisher for a topic
func (ps *Handle) NewPublisher(topic string, config pubsubinterface.TopicConfig) (pubsubinterface.Publisher, error) {
	topicQos, err := topicConfigToZenohQos(config)
	if err != nil {
		return nil, err
	}

	publisher := &publisherHandle{topicName: topic, zenohHandle: ps.zenohHandle}
	if err := ps.zenohHandle.ImwCreatePublisher(addTopicPrefix(topic), topicQos); err != nil {
		return nil, err
	}
	return publisher, nil
}

// NewSubscription will create a subscription to the given topic, using the exemplar proto as the
// type expected to be called by the msgCallback.
// The errCallback is invoked when unmarshaling the payload fails; its first argument receives
// the raw packet bytes (as a string) and its second argument receives the unmarshal error.
func (ps *Handle) NewSubscription(topic string, config pubsubinterface.TopicConfig, exemplar proto.Message, msgCallback func(proto.Message), errCallback func(string, error)) (pubsubinterface.Subscription, error) {
	topicQos, err := topicConfigToZenohQos(config)
	if err != nil {
		return nil, err
	}

	subscription := &subscriptionHandle{
		topicName:     topic,
		fullTopicName: addTopicPrefix(topic),
		zenohHandle:   ps.zenohHandle,
		exemplar:      exemplar,
		callback: func(sub *subscriptionHandle, topic string, bytes []byte) {
			packet := &pubsubpb.PubSubPacket{}
			if err := proto.Unmarshal(bytes, packet); err != nil {
				log.Errorf("Failed to unmarshal packet: %v", err)
				return
			}

			msg := sub.exemplar.ProtoReflect().New().Interface()
			if err := packet.GetPayload().UnmarshalTo(msg); err != nil {
				errCallback(string(bytes), err)
				return
			}

			msgCallback(msg)
		},
	}
	subh := cgo.NewHandle(subscription)
	subscription.subHandle = subh

	if err := ps.zenohHandle.ImwCreateSubscription(subscription.fullTopicName, subscription, topicQos); err != nil {
		return nil, err
	}

	return subscription, nil
}

// NewRawSubscription will create a raw subscription to the given topic, passing the full packet to callback.
func (ps *Handle) NewRawSubscription(topic string, config pubsubinterface.TopicConfig, callback func(*pubsubpb.PubSubPacket)) (pubsubinterface.Subscription, error) {
	topicQos, err := topicConfigToZenohQos(config)
	if err != nil {
		return nil, err
	}

	subscription := &subscriptionHandle{
		topicName:     topic,
		fullTopicName: addTopicPrefix(topic),
		zenohHandle:   ps.zenohHandle,
		callback: func(sub *subscriptionHandle, topic string, bytes []byte) {
			packet := &pubsubpb.PubSubPacket{}
			if err := proto.Unmarshal(bytes, packet); err != nil {
				log.Errorf("Failed to unmarshal packet: %v", err)
				return
			}

			callback(packet)
		},
	}
	subh := cgo.NewHandle(subscription)
	subscription.subHandle = subh

	if err := ps.zenohHandle.ImwCreateSubscription(subscription.fullTopicName, subscription, topicQos); err != nil {
		return nil, err
	}

	return subscription, nil
}

// DeclareLivelinessToken declares a liveliness token on the given key expression.
//
// Liveliness is a feature of Zenoh that allows participants of a Zenoh
// network to keep track of each other's availability. Participants announce
// their availability by declaring a liveliness token on a key expression.
// Other participants can subscribe to notifications about changes in the
// availability status by calling `CreateLivelinessSubscription`.
// Subscribers will receive notifications when the following events occur:
//   - The participant that declared a liveliness token becomes unavailable
//     for any reason, such as a network partition or a process crash.
//   - The participant that declared a liveliness token drops that token
//     (see `DropLivelinessToken` method).
//   - The participant that was unavailable becomes available again.
func (ps *Handle) DeclareLivelinessToken(keyExpr string) error {
	return ps.zenohHandle.ImwDeclareLivelinessToken(keyExpr)
}

// DropLivelinessToken drops the liveliness token that was declared on the given key expression.
func (ps *Handle) DropLivelinessToken(keyExpr string) error {
	return ps.zenohHandle.ImwDropLivelinessToken(keyExpr)
}

// NewLivelinessSubscription subscribes to liveliness notifications matching the given key expression.
//
// Parameters:
//   - keyExpr - key expression to subscribe to.
//   - notifyAboutExistingTokens - whether to receive notifications about tokens that had been declared before NewLivelinessSubscription was called.
//   - msgCallback - called when state of a liveliness token declared on a matching key expression changes.
//     Callback parameters:
//   - key - key expression whose liveliness token's state has changed.
//   - alive - whether that token is currently alive.
func (ps *Handle) NewLivelinessSubscription(keyExpr string, notifyAboutExistingTokens bool, msgCallback func(string, bool)) (pubsubinterface.LivelinessSubscription, error) {
	subscription := &livelinessSubscriptionHandle{
		keyExpr:     keyExpr,
		zenohHandle: ps.zenohHandle,
		callback: func(sub *livelinessSubscriptionHandle, key string, alive bool) {
			msgCallback(key, alive)
		},
	}
	subh := cgo.NewHandle(subscription)
	subscription.subHandle = subh

	if err := ps.zenohHandle.ImwCreateLivelinessSubscription(subscription.keyExpr, notifyAboutExistingTokens, subscription); err != nil {
		return nil, err
	}

	return subscription, nil
}

func (q *livelinessQueryHandle) Close() {
	q.closeOnce.Do(func() {
		q.queryHandle.Delete()
	})
}

// LivelinessGet fetches currently available liveliness tokens matching the given key expression.
// Returns immediately. Liveliness tokens are passed to the caller via callbacks.
//
// Parameters:
//   - keyExpr - key expression for matching liveliness tokens.
//   - callback - function that is called when Zenoh finds a liveliness token.
//     It is called once for each token, and may be called in a different goroutine.
//     The function takes the key expression on which the token was declared.
//   - onDone - function that is called when Zenoh finds all liveliness tokens.
//     It may be called in a different goroutine, but it will be called after all
//     currently running callbacks complete.
//     The function's argument is the key expression that was passed to LivelinessGet.
func (ps *Handle) LivelinessGet(keyExpr string, callback func(string), onDone func(string)) (pubsubinterface.LivelinessGetQuery, error) {
	query := &livelinessQueryHandle{
		callback: callback,
		onDone:   onDone,
	}
	qh := cgo.NewHandle(query)
	query.queryHandle = qh

	if err := ps.zenohHandle.ImwLivelinessGet(keyExpr, query); err != nil {
		return nil, err
	}

	return query, nil
}

// LivelinessGetAllSynchronous fetches currently available liveliness tokens matching the given key expression.
// Blocks until all tokens are found.
//
// Parameters:
//   - keyExpr - key expression for matching liveliness tokens.
func (ps *Handle) LivelinessGetAllSynchronous(keyExpr string) ([]string, error) {
	result := []string{}
	doneCh := make(chan struct{})

	callback := func(key string) {
		result = append(result, key)
	}

	onDone := func(keyexpr string) {
		doneCh <- struct{}{}
	}

	query, err := ps.LivelinessGet(keyExpr, callback, onDone)
	if err != nil {
		return nil, err
	}
	defer query.Close()

	// Waiting for the `onDone` callback to be called.
	// Since the timeout is enforced by Zenoh, we don't need context.WithTimeout.
	// We can simply wait for a value to appear in doneCh.
	log.Info("[LivelinessGetAllSynchronous] Waiting for the onDone callback")
	<-doneCh
	log.Info("[LivelinessGetAllSynchronous] Done waiting")

	return result, nil
}

func (ps *Handle) createMessageSubscription(
	topicName, fullTopicName, topicQos string,
	callback func(sub *subscriptionHandle, key string, bytes []byte, isDelete bool),
) (*subscriptionHandle, error) {
	sub := &subscriptionHandle{
		topicName:       topicName,
		fullTopicName:   fullTopicName,
		zenohHandle:     ps.zenohHandle,
		acceptEncoding:  isProtobufEncoding,
		messageCallback: callback,
	}
	sub.subHandle = cgo.NewHandle(sub)

	messageSubCtx, err := ps.zenohHandle.ImwCreateMessageSubscription(fullTopicName, sub, topicQos)
	if err != nil {
		sub.subHandle.Delete()
		return nil, err
	}
	sub.messageSubscriptionContext = messageSubCtx
	return sub, nil
}

// NewKVStoreSubscription creates a subscription to the given key that is stored in the KV store.
//
// This function differs from other NewXXXXSubscription functions in the following ways:
//   - It doesn't modify the key in any way, e.g. doesn't add the `in/` prefix we use for pub/sub.
//   - When the value corresponding to the given key changes, this function expects to receive `anypb.Any`,
//     not `pubsubpb.PubSubPacket`.
//   - Raw-byte (`APPLICATION_OCTET_STREAM`) values are ignored so Go KVStore watches only decode protobuf
//     (`VARINT_PREFIXED_BYTES` and `APPLICATION_PROTOBUF`) updates, whereas Zenoh `DELETE` tombstones carry no prior
//     encoding so `deletionCallback` still fires when a raw-byte key matching `key` is deleted.
func (ps *Handle) NewKVStoreSubscription(key string, config pubsubinterface.TopicConfig, msgCallback func(string, *anypb.Any), deletionCallback func(string)) (pubsubinterface.Subscription, error) {
	log.Infof("KVStore Subscribe for key: %s", key)
	topicQos, err := topicConfigToZenohQos(config)
	if err != nil {
		return nil, err
	}

	sub, err := ps.createMessageSubscription(
		key,
		key, // Not adding a prefix
		topicQos,
		func(_ *subscriptionHandle, key string, bytes []byte, isDelete bool) {
			if isDelete {
				if deletionCallback != nil {
					deletionCallback(key)
				}
				return
			}
			anyVal := &anypb.Any{} // It's Any, not a PubSubPacket.
			if err := proto.Unmarshal(bytes, anyVal); err != nil {
				log.Errorf("Failed to unmarshal packet: %v", err)
				return
			}
			if msgCallback != nil {
				msgCallback(key, anyVal)
			}
		},
	)
	if err != nil {
		return nil, err
	}
	return sub, nil
}

// KVStore returns an interface to the KVStore associated with this pubsub
// instance.
func (ps *Handle) KVStore() kvstore.KVStore {
	return &kvStoreHandle{ps: ps, zenohHandle: ps.zenohHandle}
}

// KVStoreReplicated returns an interface to the replicated KVStore associated with this pubsub
// instance.
func (ps *Handle) KVStoreReplicated() kvstore.KVStore {
	return &kvStoreHandle{ps: ps, zenohHandle: ps.zenohHandle, keyPrefix: replicationKeyPrefix}
}

func (ps *Handle) ReplicatedKVStoreForWorkcell() (kvstore.KVStore, error) {
	localKVStore := ps.KVStore()
	any, err := localKVStore.Get(workcellInfoKey, nil /* timeout */)
	if err != nil {
		return nil, err
	}

	workcellInfo := &workcellinfopb.WorkcellInfo{}
	if err := any.UnmarshalTo(workcellInfo); err != nil {
		return nil, err
	}

	prefix := fmt.Sprintf("%s/%s", replicationKeyPrefix, workcellInfo.WorkcellName)
	return ps.KVStoreWithPrefix(prefix), nil
}

func (ps *Handle) GlobalReplicatedKVStore() kvstore.KVStore {
	return ps.KVStoreWithPrefix(fmt.Sprintf("%s/global", replicationKeyPrefix))
}

// KVStoreWithPrefix returns an interface to the KVStore associated with this pubsub
// but default key prefixes are overridden with the given prefix.
func (ps *Handle) KVStoreWithPrefix(prefix string) kvstore.KVStore {
	return &kvStoreHandle{ps: ps, zenohHandle: ps.zenohHandle, keyPrefix: prefix}
}

// Close the PubSub connection and free associated resources.
// Note: The underlying Zenoh session is kept alive by default for the lifetime
// of the process.
func (ps *Handle) Close() {
	ps.closeOnce.Do(func() {
		_ = ps.zenohHandle.ImwFini()
	})
}

type subscriptionHandle struct {
	topicName                  string
	fullTopicName              string
	zenohHandle                zenohHandle
	callback                   func(sub *subscriptionHandle, topic string, bytes []byte)
	acceptEncoding             func(imwEncoding) bool
	messageCallback            func(sub *subscriptionHandle, topic string, bytes []byte, isDelete bool)
	messageSubscriptionContext unsafe.Pointer

	callbackPtr unsafe.Pointer
	exemplar    proto.Message

	subHandle cgo.Handle
	closeOnce sync.Once
}

func (s *subscriptionHandle) TopicName() string { return s.topicName }

func (s *subscriptionHandle) Close() {
	s.closeOnce.Do(func() {
		if s.messageSubscriptionContext != nil {
			if err := s.zenohHandle.ImwDestroyMessageSubscription(s.fullTopicName, s.messageSubscriptionContext); err != nil {
				panic(err)
			}
			s.messageSubscriptionContext = nil
		} else if err := s.zenohHandle.ImwDestroySubscription(s.fullTopicName, s); err != nil {
			panic(err)
		}
		s.subHandle.Delete()
	})
}

// livelinessSubscriptionHandle is a handle for a subscription to
// liveliness notifications.
type livelinessSubscriptionHandle struct {
	keyExpr     string
	zenohHandle zenohHandle
	callback    func(sub *livelinessSubscriptionHandle, key string, alive bool)

	callbackPtr unsafe.Pointer

	subHandle cgo.Handle
	closeOnce sync.Once
}

// Close unsubscribes from liveliness notifications.
func (s *livelinessSubscriptionHandle) Close() {
	s.closeOnce.Do(func() {
		if err := s.zenohHandle.ImwDestroyLivelinessSubscription(s.keyExpr, s); err != nil {
			panic(err)
		}
		s.subHandle.Delete()
	})
}

// livelinessQueryHandle is a handle for LivelinessGet queries.
type livelinessQueryHandle struct {
	callback func(key string)
	onDone   func(keyexpr string)

	queryHandle cgo.Handle
	closeOnce   sync.Once
}

type publisherHandle struct {
	topicName   string
	zenohHandle zenohHandle
	closeOnce   sync.Once
}

func (p *publisherHandle) TopicName() string { return p.topicName }

func (p *publisherHandle) PublishAny(msg *anypb.Any) error {
	packet := &pubsubpb.PubSubPacket{
		PublishTime: timestamppb.New(time.Now()),
		Payload:     msg,
	}

	return p.publishPacket(packet)
}

func (p *publisherHandle) Publish(msg proto.Message) error {
	packet := &pubsubpb.PubSubPacket{
		PublishTime: timestamppb.New(time.Now()),
		Payload:     &anypb.Any{},
	}

	if err := packet.GetPayload().MarshalFrom(msg); err != nil {
		return err
	}

	return p.publishPacket(packet)
}

func (p *publisherHandle) publishPacket(packet *pubsubpb.PubSubPacket) error {
	bytes, err := proto.Marshal(packet)
	if err != nil {
		return err
	}
	return p.zenohHandle.ImwPublish(addTopicPrefix(p.topicName), bytes)
}

func (p *publisherHandle) HasMatchingSubscribers() (bool, error) {
	return p.zenohHandle.ImwPublisherHasMatchingSubscribers(addTopicPrefix(p.topicName))
}

func (p *publisherHandle) Close() {
	p.closeOnce.Do(func() {
		if err := p.zenohHandle.ImwDestroyPublisher(addTopicPrefix(p.topicName)); err != nil {
			panic(err)
		}
	})
}

type kvStoreHandle struct {
	ps          *Handle
	zenohHandle zenohHandle
	keyPrefix   string
}

func (kv *kvStoreHandle) addKeyPrefix(key string) string {
	keyPrefix := defaultKeyPrefix
	if kv.keyPrefix != "" {
		keyPrefix = kv.keyPrefix
	}
	if key == "" {
		return keyPrefix
	}
	if key[0] == '/' {
		return keyPrefix + key
	}
	return keyPrefix + "/" + key
}

func (kv *kvStoreHandle) SetWithVerification(ctx context.Context, key string, value proto.Message, opts ...kvstore.SetWithVerificationOption) error {
	valueAny, ok := value.(*anypb.Any)
	if !ok {
		var err error
		valueAny, err = anypb.New(value)
		if err != nil {
			return err
		}
	}

	return kv.SetAnyWithVerification(ctx, key, valueAny, opts...)
}

func wrapContextDeadlineErr(ctx context.Context, deadlinePrefix string, key string) error {
	err := ctx.Err()
	if err == nil {
		return nil
	}
	if errors.Is(err, context.DeadlineExceeded) {
		return fmt.Errorf("timeout waiting for %s%q: %w", deadlinePrefix, key, kvstore.ErrDeadlineExceeded)
	}
	return fmt.Errorf("context canceled while waiting for %q: %w", key, err)
}

func marshalAnyWithSizeWarning(key string, valueAny *anypb.Any) ([]byte, error) {
	valueBytes, err := proto.Marshal(valueAny)
	if err != nil {
		return nil, err
	}
	if len(valueBytes) > payloadByteSizeWarningThreshold {
		log.Warningf("Setting value with large byte size (actual: %d, threshold: %d) for key %q. This can lead to performance issues.", len(valueBytes), payloadByteSizeWarningThreshold, key)
	}
	return valueBytes, nil
}

func (kv *kvStoreHandle) SetAnyWithVerification(ctx context.Context, key string, valueAny *anypb.Any, opts ...kvstore.SetWithVerificationOption) error {
	if ctx == nil {
		ctx = context.Background()
	}
	if _, ok := ctx.Deadline(); !ok {
		var cancel context.CancelFunc
		ctx, cancel = context.WithTimeout(ctx, kvStoreTiming.defaultVerificationTimeout)
		defer cancel()
	}

	options := kvstore.SetWithVerificationOptions{
		Mode: kvstore.HighConsistency,
	}
	for _, opt := range opts {
		opt(&options)
	}
	switch options.Mode {
	case kvstore.HighConsistency, kvstore.FirstReply:
	default:
		return fmt.Errorf("unsupported verification mode: %v", options.Mode)
	}

	if err := validZenohKey(key); err != nil {
		return err
	}
	if err := wrapContextDeadlineErr(ctx, "verification for key ", key); err != nil {
		return err
	}

	prefixedKey := kv.addKeyPrefix(key)
	log.Infof("KVStore SetWithVerification for key: %s", prefixedKey)
	valueBytes, err := marshalAnyWithSizeWarning(key, valueAny)
	if err != nil {
		return err
	}

	var initial rawKeyState
	if options.Mode == kvstore.HighConsistency {
		timeout := kvStoreTiming.highConsistencyInitialGetTimeout
		msg, err := kv.getEncodedMessage(ctx, prefixedKey, &timeout, false)
		if err == nil {
			initial = msg.toRawKeyState()
		} else if !errors.Is(err, kvstore.ErrNotFound) {
			// If the initial read failed for another reason (e.g. timeout),
			// we log a warning and proceed without an initial value.
			// Leaving initial unset means that if a value actually existed
			// in the store and we couldn't read it, the verification loop
			// will treat any non-matching value as a conflict and abort.
			log.Warningf("Initial read failed during high consistency check for key %q: %v", key, err)
		}
	}

	if err := wrapContextDeadlineErr(ctx, "verification for key ", key); err != nil {
		return err
	}
	if err := kv.zenohHandle.ImwSet(prefixedKey, valueBytes); err != nil {
		return err
	}

	return kv.waitForVerification(ctx, verificationRequest{
		prefixedKey: prefixedKey,
		key:         key,
		valueBytes:  valueBytes,
		initial:     initial,
	}, options)
}

// TODO(methyldragon): Remove the deprecated highConsistency parameter so the two-argument
// Set(key, value) signature becomes the canonical unverified write API.
func (kv *kvStoreHandle) Set(key string, value proto.Message, highConsistency ...bool) error {
	valueAny, ok := value.(*anypb.Any)
	if !ok {
		var err error
		valueAny, err = anypb.New(value)
		if err != nil {
			return err
		}
	}

	return kv.SetAny(key, valueAny, highConsistency...)
}

// TODO(methyldragon): Remove the deprecated highConsistency parameter so the two-argument
// SetAny(key, valueAny) signature becomes the canonical unverified write API.
func (kv *kvStoreHandle) SetAny(key string, valueAny *anypb.Any, highConsistency ...bool) error {
	if len(highConsistency) > 1 {
		return fmt.Errorf("at most one highConsistency value may be specified, got %d", len(highConsistency))
	}
	useHighConsistency := false
	if len(highConsistency) > 0 {
		useHighConsistency = highConsistency[0]
	}

	if useHighConsistency {
		logDeprecatedHighConsistencyWarning.Do(func() {
			log.Warning("Passing highConsistency to Set() or SetAny() is deprecated. Use SetWithVerification() or SetAnyWithVerification() instead.")
		})
		ctx, cancel := context.WithTimeout(context.Background(), kvStoreTiming.defaultVerificationTimeout)
		defer cancel()
		return kv.SetAnyWithVerification(ctx, key, valueAny)
	}

	if err := validZenohKey(key); err != nil {
		return err
	}

	prefixedKey := kv.addKeyPrefix(key)
	log.Infof("KVStore Set for key: %s", prefixedKey)
	valueBytes, err := marshalAnyWithSizeWarning(key, valueAny)
	if err != nil {
		return err
	}

	return kv.zenohHandle.ImwSet(prefixedKey, valueBytes)
}

type encodedMessage struct {
	bytes    []byte
	encoding imwEncoding
	isProto  bool
}

func (m encodedMessage) toRawKeyState() rawKeyState {
	return rawKeyState{
		bytes:   m.bytes,
		isProto: m.isProto,
		exists:  true,
	}
}

type rawKeyState struct {
	bytes   []byte
	isProto bool
	exists  bool
}

type verificationRequest struct {
	prefixedKey string
	key         string
	valueBytes  []byte
	initial     rawKeyState
}

// classifyRawStateRead translates the output of getEncodedMessage into a rawKeyState.
// A zero rawKeyState with nil error represents an unset key (kvstore.ErrNotFound).
func classifyRawStateRead(key string, msg encodedMessage, err error) (rawKeyState, error) {
	switch {
	case err == nil:
		return msg.toRawKeyState(), nil
	case errors.Is(err, kvstore.ErrNotFound):
		return rawKeyState{}, nil
	case errors.Is(err, kvstore.ErrDeadlineExceeded):
		// Transient network timeout reading value. Propagate to retry.
		return rawKeyState{}, err
	default:
		return rawKeyState{}, fmt.Errorf("failed to read current state for key %q during verification check: %w", key, err)
	}
}

func evaluateVerificationMessage(key string, valueBytes []byte, initial rawKeyState, current rawKeyState, mode kvstore.VerificationMode) error {
	if mode == kvstore.FirstReply {
		// Retry when missing or still holding a prior raw-byte value before ImwSet lands.
		if current.exists && current.isProto {
			return nil
		}
		return kvstore.ErrDeadlineExceeded
	}

	// HighConsistency mode
	if current.exists && current.isProto && bytes.Equal(current.bytes, valueBytes) {
		return nil
	}
	if current.exists != initial.exists || current.isProto != initial.isProto || (current.isProto && !bytes.Equal(current.bytes, initial.bytes)) {
		return backoff.Permanent(fmt.Errorf("value for key %q was modified by another process while waiting for high consistency: %w", key, kvstore.ErrAborted))
	}
	return kvstore.ErrDeadlineExceeded
}

// waitForVerification polls the KVStore until the specified key converges to req.valueBytes.
//
// It uses exponential backoff internally via the backoff library until ctx expires or is canceled.
// Under HighConsistency mode, it aborts with kvstore.ErrAborted if the value changes to a value other than the newly-written
// valueBytes (or switches between unset, Protobuf, and raw-byte states), indicating a race condition with other writers.
// Under FirstReply mode, it returns as soon as any Protobuf value exists.
//
// Returns kvstore.ErrDeadlineExceeded if the value did not converge in time.
func (kv *kvStoreHandle) waitForVerification(ctx context.Context, req verificationRequest, options kvstore.SetWithVerificationOptions) error {
	if ctx == nil {
		ctx = context.Background()
	}

	b := backoff.NewExponentialBackOff()
	b.InitialInterval = kvStoreTiming.verificationRetryDelayMin
	b.MaxInterval = kvStoreTiming.verificationRetryDelayMax
	b.Multiplier = kvStoreTiming.verificationRetryDelayFactor
	b.MaxElapsedTime = 0 // Handled by ctx timeout

	operation := func() error {
		if err := ctx.Err(); err != nil {
			return backoff.Permanent(err)
		}

		timeout := kvStoreTiming.verificationGetTimeout
		msg, err := kv.getEncodedMessage(ctx, req.prefixedKey, &timeout, options.Mode == kvstore.FirstReply)
		current, err := classifyRawStateRead(req.key, msg, err)
		if err != nil {
			if errors.Is(err, kvstore.ErrDeadlineExceeded) {
				return err // Retryable
			}
			return backoff.Permanent(err)
		}

		return evaluateVerificationMessage(req.key, req.valueBytes, req.initial, current, options.Mode)
	}

	if err := backoff.Retry(operation, backoff.WithContext(b, ctx)); err != nil {
		// Check for permanent errors first before overriding with the timeout error.
		if !errors.Is(err, kvstore.ErrDeadlineExceeded) && !errors.Is(err, context.DeadlineExceeded) {
			return err
		}

		if ctxErr := wrapContextDeadlineErr(ctx, "verification for key ", req.key); ctxErr != nil {
			return ctxErr
		}
		return fmt.Errorf("timeout waiting for verification for key %q: %w", req.key, kvstore.ErrDeadlineExceeded)
	}
	return nil
}

type queryOptions struct {
	timeout                    *time.Duration
	keysOnly                   bool
	includeNonProtobufMetadata bool
}

type queryHandle struct {
	onMessage                  func(keyexpr string, bytes []byte, encoding imwEncoding)
	done                       func(keyexpr string)
	keysOnly                   bool
	includeNonProtobufMetadata bool

	handle      cgo.Handle
	closed      atomic.Bool
	releaseOnce sync.Once
}

func (q *queryHandle) Close() {
	q.closed.Store(true)
}

type queryableHandle struct {
	zenohHandle zenohHandle
	keyexpr     string
	callback    func(key string, query []byte, context unsafe.Pointer)
	handle      cgo.Handle
	closeOnce   sync.Once
}

func (q *queryableHandle) Reply(key string, context unsafe.Pointer, reply proto.Message) error {
	replyAny, ok := reply.(*anypb.Any)
	if !ok {
		var err error
		replyAny, err = anypb.New(reply)
		if err != nil {
			return err
		}
	}
	bytes, err := proto.Marshal(replyAny)
	if err != nil {
		return err
	}
	return q.zenohHandle.ImwQueryableReply(context, key, bytes)
}

func (q *queryableHandle) Close() {
	q.closeOnce.Do(func() {
		if err := q.zenohHandle.ImwDestroyQueryable(q.keyexpr, q); err != nil {
			panic(err)
		}
		q.handle.Delete()
	})
}

//export intrinsic_ImwQueryableStaticCallback
func intrinsic_ImwQueryableStaticCallback(keyexpr unsafe.Pointer, queryBytes unsafe.Pointer, queryBytesLen C.size_t, queryContext unsafe.Pointer, userContext unsafe.Pointer) {
	if userContext == nil {
		return
	}
	h := *(*cgo.Handle)(userContext)
	qh := h.Value().(*queryableHandle)
	qh.callback(C.GoString((*C.char)(keyexpr)), C.GoBytes(queryBytes, C.int(queryBytesLen)), queryContext)
}

func (ps *Handle) CreateQueryable(keyexpr string, callback func(string, []byte, unsafe.Pointer)) (*queryableHandle, error) {
	qh := &queryableHandle{
		zenohHandle: ps.zenohHandle,
		keyexpr:     keyexpr,
		callback:    callback,
	}
	qh.handle = cgo.NewHandle(qh)
	if err := ps.zenohHandle.ImwCreateQueryable(keyexpr, qh, false); err != nil {
		qh.handle.Delete()
		return nil, err
	}
	return qh, nil
}

func (kv *kvStoreHandle) GetAll(key string, valueCallback func(*anypb.Any), ondoneCallback func(string)) (kvstore.KVQuery, error) {
	if err := kvstore.ValidZenohKeyexpr(key); err != nil {
		return nil, err
	}
	queryCallback := func(keyexpr string, bytes []byte, _ imwEncoding) {
		val := &anypb.Any{}
		if err := proto.Unmarshal(bytes, val); err != nil {
			log.Errorf("Failed to unmarshal KVStore value for %q: %v", keyexpr, err)
			return
		}
		if valueCallback != nil {
			valueCallback(val)
		}
	}
	return kv.queryMessages(kv.addKeyPrefix(key), queryCallback, ondoneCallback, queryOptions{})
}

func (kv *kvStoreHandle) ListAllKeys(key string, keyCallback func(string), ondoneCallback func(string)) (kvstore.KVQuery, error) {
	if err := kvstore.ValidZenohKeyexpr(key); err != nil {
		return nil, err
	}
	queryCallback := func(keyexpr string, _ []byte, _ imwEncoding) {
		if keyCallback != nil {
			keyCallback(keyexpr)
		}
	}
	return kv.queryMessages(kv.addKeyPrefix(key), queryCallback, ondoneCallback, queryOptions{
		keysOnly:                   true,
		includeNonProtobufMetadata: true,
	})
}

// queryMessages invokes onMessage for each matching PUT message according to opts
// (DELETE tombstones are always skipped; raw-byte messages are skipped unless
// opts.includeNonProtobufMetadata is true; payloads are skipped when
// opts.keysOnly is true or for non-Protobuf messages).
// The key expression is used as-is, i.e. no prefixes are added to it.
//
// This function is not exported because the raw keys contain prefixes not known
// to the client code, such as `kv_store` or `kv_store_repl`.
func (kv *kvStoreHandle) queryMessages(rawKey string, onMessage func(keyexpr string, bytes []byte, encoding imwEncoding), ondoneCallback func(string), opts queryOptions) (kvstore.KVQuery, error) {
	qh := &queryHandle{
		onMessage:                  onMessage,
		done:                       ondoneCallback,
		keysOnly:                   opts.keysOnly,
		includeNonProtobufMetadata: opts.includeNonProtobufMetadata,
	}
	qh.handle = cgo.NewHandle(qh)

	var timeoutMs uint64
	if opts.timeout != nil && *opts.timeout > 0 {
		timeoutMs = uint64(max(opts.timeout.Milliseconds(), 1))
	}

	if err := kv.zenohHandle.ImwQueryMessages(rawKey, qh, timeoutMs); err != nil {
		qh.releaseOnce.Do(qh.handle.Delete)
		return nil, err
	}

	return qh, nil
}

func (kv *kvStoreHandle) Get(key string, timeout *time.Duration) (*anypb.Any, error) {
	if err := kvstore.ValidZenohKey(key); err != nil {
		return nil, err
	}
	prefixedKey := kv.addKeyPrefix(key)
	log.Infof("KVStore Get for key: %s", prefixedKey)
	return kv.getRaw(prefixedKey, timeout)
}

// decodeProtoAny validates protobuf encoding and unmarshals `msg` into an Any.
func decodeProtoAny(key string, msg encodedMessage) (*anypb.Any, error) {
	if !msg.isProto {
		if msg.encoding == imwEncodingApplicationOctetStream {
			return nil, fmt.Errorf("key %q stores raw bytes, not a protobuf message: %w", key, kvstore.ErrWrongEncoding)
		}
		return nil, fmt.Errorf("key %q has unsupported non-protobuf encoding (%d): %w", key, msg.encoding, kvstore.ErrWrongEncoding)
	}
	val := &anypb.Any{}
	if err := proto.Unmarshal(msg.bytes, val); err != nil {
		return nil, fmt.Errorf("failed to unmarshal value for %q: %w", key, err)
	}
	return val, nil
}

// getRaw returns the value for the given key.
// The key is used as-is, i.e. no prefixes are added to it.
//
// This function is not exported because the raw keys contain prefixes not known
// to the client code, such as `kv_store` or `kv_store_repl`.
func (kv *kvStoreHandle) getRaw(rawKey string, timeout *time.Duration) (*anypb.Any, error) {
	msg, err := kv.getEncodedMessage(context.Background(), rawKey, timeout, false)
	if err != nil {
		return nil, err
	}
	return decodeProtoAny(rawKey, msg)
}

type encodedQueryResult struct {
	message encodedMessage
	err     error
}

type encodedQueryAccumulator struct {
	rawKey           string
	resultCh         chan *encodedQueryResult
	once             sync.Once
	fallbackMu       sync.Mutex
	fallbackNonProto *encodedMessage
}

func (a *encodedQueryAccumulator) sendFirst(msg encodedMessage, err error) {
	a.once.Do(func() {
		a.resultCh <- &encodedQueryResult{message: msg, err: err}
	})
}

func (a *encodedQueryAccumulator) sendFallbackOrErr(ctx context.Context, fallbackErr error) {
	a.fallbackMu.Lock()
	fb := a.fallbackNonProto
	a.fallbackMu.Unlock()
	if fb != nil && !errors.Is(ctx.Err(), context.Canceled) {
		a.sendFirst(*fb, nil)
		return
	}
	a.sendFirst(encodedMessage{}, fallbackErr)
}

func (a *encodedQueryAccumulator) onMessage(_ string, bytes []byte, encoding imwEncoding) {
	if isProtobufEncoding(encoding) {
		a.sendFirst(encodedMessage{bytes: bytes, encoding: encoding, isProto: true}, nil)
		return
	}
	a.fallbackMu.Lock()
	if a.fallbackNonProto == nil {
		a.fallbackNonProto = &encodedMessage{bytes: bytes, encoding: encoding, isProto: false}
	}
	a.fallbackMu.Unlock()
}

func (a *encodedQueryAccumulator) onDone(ctx context.Context) {
	if err := wrapContextDeadlineErr(ctx, "", a.rawKey); err != nil {
		a.sendFallbackOrErr(ctx, err)
		return
	}
	a.sendFallbackOrErr(ctx, fmt.Errorf("%q not found: %w", a.rawKey, kvstore.ErrNotFound))
}

// getEncodedMessage returns the first Protobuf PUT message (with its encoding
// metadata) for the given key, falling back to a non-Protobuf reply only if no
// matching queryable returns Protobuf before query completion.
// The key is used as-is, i.e. no prefixes are added to it.
func (kv *kvStoreHandle) getEncodedMessage(ctx context.Context, rawKey string, timeout *time.Duration, keysOnly bool) (encodedMessage, error) {
	if ctx == nil {
		ctx = context.Background()
	}
	var cancel context.CancelFunc
	if timeout != nil {
		ctx, cancel = context.WithTimeout(ctx, *timeout)
		defer cancel()
	}
	if err := wrapContextDeadlineErr(ctx, "", rawKey); err != nil {
		return encodedMessage{}, err
	}

	var effectiveTimeout *time.Duration
	if deadline, ok := ctx.Deadline(); ok {
		// Pad the C-level Zenoh query timeout so Go's ctx.Done() is the sole
		// timeout authority and never loses a sub-millisecond truncation race
		// against onDoneCallback, while still bounding query handle cleanup.
		cTimeout := max(time.Until(deadline), 0) + 250*time.Millisecond
		effectiveTimeout = &cTimeout
	}

	acc := &encodedQueryAccumulator{
		rawKey:   rawKey,
		resultCh: make(chan *encodedQueryResult, 1),
	}

	callerDone := make(chan struct{})
	defer close(callerDone)

	go func() {
		query, err := kv.queryMessages(rawKey, acc.onMessage, func(string) { acc.onDone(ctx) }, queryOptions{
			timeout:                    effectiveTimeout,
			keysOnly:                   keysOnly,
			includeNonProtobufMetadata: true,
		})
		if err != nil {
			acc.sendFirst(encodedMessage{}, err)
			return
		}
		// Wait until getEncodedMessage returns (on the first message or ctx.Done())
		// before marking the query closed, while handleDone still owns handle.Delete().
		<-callerDone
		query.Close()
	}()

	select {
	case result := <-acc.resultCh:
		return result.message, result.err
	case <-ctx.Done():
		acc.sendFallbackOrErr(ctx, wrapContextDeadlineErr(ctx, "", rawKey))
		result := <-acc.resultCh
		return result.message, result.err
	}
}

func (kv *kvStoreHandle) Delete(key string) error {
	if err := kvstore.ValidZenohKeyexpr(key); err != nil {
		return err
	}
	prefixedKey := kv.addKeyPrefix(key)
	log.Infof("KVStore Delete for key: %s", prefixedKey)

	cPrefixedKey := C.CString(prefixedKey)
	defer C.free(unsafe.Pointer(cPrefixedKey))

	if res := C.ZenohHandleImwDeleteKeyExpr(kv.zenohHandle.Ptr(), cPrefixedKey); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

func (kv *kvStoreHandle) AdminCloudCopy(sourceKey string, targetKey string, timeout time.Duration) error {
	if err := validZenohKey(sourceKey); err != nil {
		return err
	}
	if err := validZenohKey(targetKey); err != nil {
		return err
	}
	value, err := kv.Get(sourceKey, &timeout)
	if err != nil {
		log.Errorf("Failed to get value for %q", sourceKey)
		return err
	}

	conn, err := grpc.Dial(*adminSetProxyEndpoint, grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		return fmt.Errorf("failed to create channel: %w", err)
	}
	defer conn.Close()

	client := adminsetpb.NewAdminSetServiceClient(conn)

	req := &adminsetpb.AdminSetRequest{
		Key:       targetKey,
		Value:     value,
		TimeoutMs: timeout.Milliseconds(),
	}

	ctx, cancel := context.WithTimeout(context.Background(), timeout)
	defer cancel()

	_, err = client.AdminCopy(ctx, req)
	if err != nil {
		return fmt.Errorf("gRPC call failed: %w", err)
	}

	return nil
}

func (kv *kvStoreHandle) Subscribe(
	keyExpression string, config pubsubinterface.TopicConfig, exemplar proto.Message,
	msgCallback func(string, proto.Message),
	deletionCallback func(string),
	errCallback func(string, *anypb.Any, error),
) (pubsubinterface.Subscription, error) {
	if err := kvstore.ValidZenohKeyexpr(keyExpression); err != nil {
		return nil, err
	}
	typeCheckingCallback := func(key string, any *anypb.Any) {
		msg := exemplar.ProtoReflect().New().Interface()
		if err := any.UnmarshalTo(msg); err != nil {
			if errCallback != nil {
				errCallback(key, any, err)
			}
			return
		}
		if msgCallback != nil {
			msgCallback(key, msg)
		}
	}

	return kv.ps.NewKVStoreSubscription(
		kv.addKeyPrefix(keyExpression),
		config,
		typeCheckingCallback,
		deletionCallback,
	)
}

func (kv *kvStoreHandle) SubscribeToRawValues(
	keyExpression string, config pubsubinterface.TopicConfig,
	msgCallback func(string, *anypb.Any),
	deletionCallback func(string),
) (pubsubinterface.Subscription, error) {
	if err := kvstore.ValidZenohKeyexpr(keyExpression); err != nil {
		return nil, err
	}
	return kv.ps.NewKVStoreSubscription(
		kv.addKeyPrefix(keyExpression),
		config,
		msgCallback,
		deletionCallback,
	)
}

func (kv *kvStoreHandle) GetWorkcellReplicationNamespace() (string, error) {
	key := fmt.Sprintf("%s/%s", defaultKeyPrefix, workcellInfoKey)
	any, err := kv.getRaw(key, nil /* timeout */)
	if err != nil {
		return "", err
	}

	workcellInfo := &workcellinfopb.WorkcellInfo{}
	if err := any.UnmarshalTo(workcellInfo); err != nil {
		return "", err
	}
	return workcellInfo.WorkcellName, nil
}

func (kv *kvStoreHandle) GetGlobalReplicationNamespace() string {
	return globalReplicationNamespace
}

type zenohHandle interface {
	ImwInit(config string) error
	ImwFini() error
	ImwDestroySessionWhenUnused() error
	ImwCreatePublisher(keyExpr string, qos string) error
	ImwDestroyPublisher(keyExpr string) error
	ImwPublish(keyExpr string, bytes []byte) error
	ImwPublisherHasMatchingSubscribers(keyExpr string) (bool, error)
	ImwCreateSubscription(keyExpr string, sub *subscriptionHandle, qos string) error
	ImwCreateMessageSubscription(keyExpr string, sub *subscriptionHandle, qos string) (unsafe.Pointer, error)
	ImwDestroySubscription(keyExpr string, sub *subscriptionHandle) error
	ImwDestroyMessageSubscription(keyExpr string, subscriptionContext unsafe.Pointer) error
	ImwDeclareLivelinessToken(keyExpr string) error
	ImwDropLivelinessToken(keyExpr string) error
	ImwCreateLivelinessSubscription(keyExpr string, notifyAboutExistingTokens bool, sub *livelinessSubscriptionHandle) error
	ImwDestroyLivelinessSubscription(keyExpr string, sub *livelinessSubscriptionHandle) error
	ImwLivelinessGet(keyExpr string, query *livelinessQueryHandle) error
	ImwSet(keyExpr string, value []byte) error
	ImwQueryMessages(keyExpr string, query *queryHandle, timeoutMs uint64) error
	ImwCreateQueryable(keyExpr string, queryable *queryableHandle, isRosService bool) error
	ImwDestroyQueryable(keyExpr string, queryable *queryableHandle) error
	ImwQueryableReply(queryContext unsafe.Pointer, keyExpr string, reply []byte) error
	Ptr() unsafe.Pointer
}

type zenohHandleImpl struct {
	ptr unsafe.Pointer
}

var (
	globalZenohHandle *zenohHandleImpl
	zenohHandleMutex  sync.Mutex
)

func getZenohHandle() (zenohHandle, error) {
	zenohHandleMutex.Lock()
	defer zenohHandleMutex.Unlock()

	if globalZenohHandle == nil {
		ptr := C.NewZenohHandle()
		if ptr == nil {
			return nil, fmt.Errorf("failed to create Zenoh handle")
		}

		globalZenohHandle = &zenohHandleImpl{
			ptr: ptr,
		}
	}

	return globalZenohHandle, nil
}

// DestroySessionWhenUnused hints that the Zenoh session should be closed when
// no active PubSub handles or child entities (publishers, subscriptions,
// queryables) remain.
func DestroySessionWhenUnused() error {
	zh, err := getZenohHandle()
	if err != nil {
		return err
	}
	return zh.ImwDestroySessionWhenUnused()
}

func (z *zenohHandleImpl) ImwDestroySessionWhenUnused() error {
	if res := C.ZenohHandleImwDestroySessionWhenUnused(z.ptr); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

// String type is no bueno here, pass a struct
func (z *zenohHandleImpl) ImwInit(config string) error {
	configString := C.CString(config)
	defer C.free(unsafe.Pointer(configString))
	if res := C.ZenohHandleImwInit(z.ptr, configString); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwFini() error {
	if res := C.ZenohHandleImwFini(z.ptr); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwCreatePublisher(keyExpr string, qos string) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))
	qosString := C.CString(qos)
	defer C.free(unsafe.Pointer(qosString))

	if res := C.ZenohHandleImwCreatePublisher(z.ptr, keyExprString, qosString); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

func (z *zenohHandleImpl) ImwDestroyPublisher(keyExpr string) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	if res := C.ZenohHandleImwDestroyPublisher(z.ptr, keyExprString); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

func (z *zenohHandleImpl) ImwPublish(keyExpr string, bytes []byte) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	// Avoid the malloc = copy here!
	bytesArray := C.CBytes(bytes)
	defer C.free(bytesArray)

	if res := C.ZenohHandleImwPublish(z.ptr, keyExprString, bytesArray, C.size_t(len(bytes))); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

func (z *zenohHandleImpl) ImwPublisherHasMatchingSubscribers(keyExpr string) (bool, error) {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	cbool := C.bool(false)
	if res := C.ZenohHandleImwPublisherHasMatchingSubscribers(z.ptr, keyExprString, &cbool); res != 0 {
		return false, errorFromImwRet(res)
	}

	return bool(cbool), nil
}

//export intrinsic_ImwSubscriptionCallback
func intrinsic_ImwSubscriptionCallback(keyexpr unsafe.Pointer, bytes unsafe.Pointer, bytesLen C.size_t, userContext unsafe.Pointer) {
	if userContext == nil {
		return
	}
	h := *(*cgo.Handle)(userContext)
	sub := h.Value().(*subscriptionHandle)
	sub.callback(sub, C.GoString((*C.char)(keyexpr)), C.GoBytes(bytes, C.int(bytesLen)))
}

func copyCBytes(ptr unsafe.Pointer, n uint64) ([]byte, bool) {
	if n == 0 {
		return nil, true
	}
	if ptr == nil || n > math.MaxInt32 {
		log.Errorf("Dropping IMW message with invalid buffer (ptr=%p, len=%d)", ptr, n)
		return nil, false
	}
	return C.GoBytes(ptr, C.int(n)), true
}

func (s *subscriptionHandle) handleMessage(keyexpr string, bytes unsafe.Pointer, bytesLen uint64, messageKind int, encoding imwEncoding) {
	isDelete := messageKind == imwMessageKindDelete
	if !isDelete && s.acceptEncoding != nil && !s.acceptEncoding(encoding) {
		return
	}
	var payload []byte
	if !isDelete {
		var ok bool
		payload, ok = copyCBytes(bytes, bytesLen)
		if !ok {
			return
		}
	}
	s.messageCallback(s, keyexpr, payload, isDelete)
}

//export intrinsic_ImwMessageSubscriptionCallback
func intrinsic_ImwMessageSubscriptionCallback(keyexpr unsafe.Pointer, bytes unsafe.Pointer, bytesLen C.size_t, messageKind C.int, encoding C.int, userContext C.uintptr_t) {
	if userContext == 0 {
		return
	}
	sub := cgo.Handle(userContext).Value().(*subscriptionHandle)
	sub.handleMessage(C.GoString((*C.char)(keyexpr)), bytes, uint64(bytesLen), int(messageKind), imwEncoding(encoding))
}

func (z *zenohHandleImpl) ImwCreateSubscription(keyExpr string, sub *subscriptionHandle, qos string) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	qosString := C.CString(qos)
	defer C.free(unsafe.Pointer(qosString))

	if res := C.ZenohHandleImwCreateSubscription(z.ptr, inKeyExprString, C.zenoh_handle_imw_subscription_callback_fn(C.intrinsic_ImwSubscriptionCallback), qosString, unsafe.Pointer(&sub.subHandle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwCreateMessageSubscription(keyExpr string, sub *subscriptionHandle, qos string) (unsafe.Pointer, error) {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	qosString := C.CString(qos)
	defer C.free(unsafe.Pointer(qosString))

	var messageSubCtx unsafe.Pointer
	if res := C.ZenohHandleImwCreateMessageSubscription(
		z.ptr,
		inKeyExprString,
		C.zenoh_handle_imw_subscription_message_callback_fn(C.intrinsic_ImwMessageSubscriptionCallback),
		qosString,
		C.uintptr_t(sub.subHandle),
		&messageSubCtx,
	); res != 0 {
		return nil, errorFromImwRet(res)
	}

	return messageSubCtx, nil
}

func (z *zenohHandleImpl) ImwDestroySubscription(keyExpr string, sub *subscriptionHandle) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwDestroySubscription(z.ptr, inKeyExprString, C.zenoh_handle_imw_subscription_callback_fn(C.intrinsic_ImwSubscriptionCallback), unsafe.Pointer(&sub.subHandle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwDestroyMessageSubscription(keyExpr string, subscriptionContext unsafe.Pointer) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwDestroyMessageSubscription(z.ptr, inKeyExprString, subscriptionContext); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwDeclareLivelinessToken(keyExpr string) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwDeclareLivelinessToken(z.ptr, inKeyExprString); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwDropLivelinessToken(keyExpr string) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwDropLivelinessToken(z.ptr, inKeyExprString); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

//export intrinsic_ImwLivelinessSubscriptionCallback
func intrinsic_ImwLivelinessSubscriptionCallback(keyexpr unsafe.Pointer, alive C.bool, userContext unsafe.Pointer) {
	if userContext == nil {
		return
	}
	h := *(*cgo.Handle)(userContext)
	sub := h.Value().(*livelinessSubscriptionHandle)
	sub.callback(sub, C.GoString((*C.char)(keyexpr)), bool(alive))
}

func (z *zenohHandleImpl) ImwCreateLivelinessSubscription(keyExpr string, notifyAboutExistingTokens bool, sub *livelinessSubscriptionHandle) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwCreateLivelinessSubscription(
		z.ptr,
		inKeyExprString,
		C.zenoh_handle_imw_liveliness_callback_fn(C.intrinsic_ImwLivelinessSubscriptionCallback),
		C.bool(notifyAboutExistingTokens),
		unsafe.Pointer(&sub.subHandle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwDestroyLivelinessSubscription(keyExpr string, sub *livelinessSubscriptionHandle) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwDestroyLivelinessSubscription(
		z.ptr,
		inKeyExprString,
		C.zenoh_handle_imw_liveliness_callback_fn(C.intrinsic_ImwLivelinessSubscriptionCallback),
		unsafe.Pointer(&sub.subHandle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

//export intrinsic_ImwLivelinessGetCallback
func intrinsic_ImwLivelinessGetCallback(key unsafe.Pointer, userContext unsafe.Pointer) {
	if userContext == nil {
		return
	}
	h := *(*cgo.Handle)(userContext)
	q := h.Value().(*livelinessQueryHandle)
	q.callback(C.GoString((*C.char)(key)))
}

//export intrinsic_ImwLivelinessOnDoneCallback
func intrinsic_ImwLivelinessOnDoneCallback(keyexpr unsafe.Pointer, userContext unsafe.Pointer) {
	if userContext == nil {
		return
	}
	h := *(*cgo.Handle)(userContext)
	q := h.Value().(*livelinessQueryHandle)
	q.onDone(C.GoString((*C.char)(keyexpr)))
}

func (z *zenohHandleImpl) ImwLivelinessGet(keyExpr string, query *livelinessQueryHandle) error {
	inKeyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(inKeyExprString))

	if res := C.ZenohHandleImwLivelinessGet(
		z.ptr,
		inKeyExprString,
		C.zenoh_handle_imw_liveliness_get_callback_fn(C.intrinsic_ImwLivelinessGetCallback),
		C.zenoh_handle_imw_liveliness_on_done_callback_fn(C.intrinsic_ImwLivelinessOnDoneCallback),
		unsafe.Pointer(&query.queryHandle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) imwSet(keyExpr string, value []byte, encoding imwEncoding) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	bytesArray := C.CBytes(value)
	defer C.free(bytesArray)

	if res := C.ZenohHandleImwSetWithEncoding(z.ptr, keyExprString, bytesArray, C.size_t(len(value)), C.int(encoding)); res != 0 {
		return errorFromImwRet(res)
	}
	return nil
}

func (z *zenohHandleImpl) ImwSet(keyExpr string, value []byte) error {
	return z.imwSet(keyExpr, value, imwEncodingVarintPrefixedBytes)
}

func (q *queryHandle) handleMessage(keyexpr string, responseBytes unsafe.Pointer, responseBytesLen uint64, messageKind int, encoding imwEncoding) {
	if messageKind == imwMessageKindDelete || q.onMessage == nil || q.closed.Load() {
		return
	}
	isProto := isProtobufEncoding(encoding)
	if !isProto && !q.includeNonProtobufMetadata {
		return
	}
	var payload []byte
	if isProto && !q.keysOnly {
		var ok bool
		payload, ok = copyCBytes(responseBytes, responseBytesLen)
		if !ok {
			return
		}
	}
	q.onMessage(keyexpr, payload, encoding)
}

func (q *queryHandle) handleDone(keyexpr string) {
	defer q.releaseOnce.Do(q.handle.Delete)
	if !q.closed.Load() && q.done != nil {
		q.done(keyexpr)
	}
}

//export intrinsic_ImwQueryMessageStaticCallback
func intrinsic_ImwQueryMessageStaticCallback(keyexpr unsafe.Pointer, responseBytes unsafe.Pointer, responseBytesLen C.size_t, messageKind C.int, encoding C.int, userContext C.uintptr_t) {
	if userContext == 0 || int(messageKind) == imwMessageKindDelete {
		return
	}
	callbacks := cgo.Handle(userContext).Value().(*queryHandle)
	if callbacks.closed.Load() {
		return
	}
	callbacks.handleMessage(C.GoString((*C.char)(keyexpr)), responseBytes, uint64(responseBytesLen), int(messageKind), imwEncoding(encoding))
}

//export intrinsic_ImwQueryDoneStaticCallback
func intrinsic_ImwQueryDoneStaticCallback(keyexpr unsafe.Pointer, userContext C.uintptr_t) {
	if userContext == 0 {
		return
	}
	callbacks := cgo.Handle(userContext).Value().(*queryHandle)
	callbacks.handleDone(C.GoString((*C.char)(keyexpr)))
}

func (z *zenohHandleImpl) ImwQueryMessages(keyExpr string, query *queryHandle, timeoutMs uint64) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	if res := C.ZenohHandleImwQueryMessages(z.ptr, keyExprString, C.zenoh_handle_imw_query_message_callback_fn(C.intrinsic_ImwQueryMessageStaticCallback), C.zenoh_handle_imw_message_query_on_done_fn(C.intrinsic_ImwQueryDoneStaticCallback), C.uintptr_t(query.handle), C.uint64_t(timeoutMs)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwCreateQueryable(keyExpr string, queryable *queryableHandle, isRosService bool) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	if res := C.ZenohHandleImwCreateQueryable(z.ptr, keyExprString, C.zenoh_handle_imw_queryable_callback_fn(C.intrinsic_ImwQueryableStaticCallback), unsafe.Pointer(&queryable.handle), C.bool(isRosService)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwDestroyQueryable(keyExpr string, queryable *queryableHandle) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	if res := C.ZenohHandleImwDestroyQueryable(z.ptr, keyExprString, C.zenoh_handle_imw_queryable_callback_fn(C.intrinsic_ImwQueryableStaticCallback), unsafe.Pointer(&queryable.handle)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) imwQueryableReply(queryContext unsafe.Pointer, keyExpr string, reply []byte, encoding imwEncoding) error {
	keyExprString := C.CString(keyExpr)
	defer C.free(unsafe.Pointer(keyExprString))

	replyBytes := C.CBytes(reply)
	defer C.free(replyBytes)

	if res := C.ZenohHandleImwQueryableReplyWithEncoding(z.ptr, queryContext, keyExprString, replyBytes, C.size_t(len(reply)), C.int(encoding)); res != 0 {
		return errorFromImwRet(res)
	}

	return nil
}

func (z *zenohHandleImpl) ImwQueryableReply(queryContext unsafe.Pointer, keyExpr string, reply []byte) error {
	return z.imwQueryableReply(queryContext, keyExpr, reply, imwEncodingVarintPrefixedBytes)
}

func (z *zenohHandleImpl) Ptr() unsafe.Pointer {
	return z.ptr
}
