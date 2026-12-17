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

// Package resolvingmessage wraps proto.Message values with a custom resolver for JSON marshaling.
package resolvingmessage

import (
	"encoding/json"

	"intrinsic/util/proto/protoio"
	"intrinsic/util/proto/registryutil"

	"google.golang.org/protobuf/encoding/protojson"
	"google.golang.org/protobuf/proto"
)

// Message represents a proto.Message with a custom resolver for JSON marshaling.
type Message interface {
	proto.Message
	protoio.Resolver
	json.Marshaler
}

// TypedMessage represents a Message with a typed getter for the underlying message.
type TypedMessage[T proto.Message] interface {
	Message
	Typed() T
}

type resolvingMessage[T proto.Message] struct {
	proto.Message
	protoio.Resolver
}

func (m resolvingMessage[T]) MarshalJSON() ([]byte, error) {
	return (protojson.MarshalOptions{Resolver: m.Resolver}).Marshal(m.Message)
}

func (m resolvingMessage[T]) Typed() T {
	return m.Message.(T)
}

// New creates a Message. If resolver is nil, registryutil.EmptyResolver is used.
func New(resolver protoio.Resolver, message proto.Message) Message {
	if resolver == nil {
		resolver = registryutil.EmptyResolver
	}
	return resolvingMessage[proto.Message]{
		Message:  message,
		Resolver: resolver,
	}
}

// NewTyped creates a TypedMessage. If resolver is nil, registryutil.EmptyResolver is used.
func NewTyped[T proto.Message](resolver protoio.Resolver, message T) TypedMessage[T] {
	if resolver == nil {
		resolver = registryutil.EmptyResolver
	}
	return resolvingMessage[T]{
		Message:  message,
		Resolver: resolver,
	}
}
