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

// Package connect provides utility functions for connecting to gRPC services defined by GrpcConnection messages.
package connect

import (
	"context"
	"errors"
	"fmt"
	"maps"
	"strings"

	log "github.com/golang/glog"
	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/metadata"

	gcpb "intrinsic/assets/proto/v1/grpc_connection_go_proto"
)

// errNilConnection is returned when the provided GrpcConnection is nil.
var errNilConnection = errors.New("connection is nil")

// formatHeaderForLog redacts header values except the non-sensitive routing key
// x-resource-instance-name so potential credentials or tokens are not logged.
func formatHeaderForLog(key, value string) string {
	switch strings.TrimSpace(strings.ToLower(key)) {
	case "x-resource-instance-name":
		return fmt.Sprintf("%q=%q", key, value)
	default:
		return fmt.Sprintf("%q=<redacted>", key)
	}
}

func withConnectionMetadata(callCtx context.Context, connMD metadata.MD) context.Context {
	existing, ok := metadata.FromOutgoingContext(callCtx)
	if !ok || len(existing) == 0 {
		return metadata.NewOutgoingContext(callCtx, connMD)
	}
	maps.Copy(existing, connMD)
	return metadata.NewOutgoingContext(callCtx, existing)
}

// Connect creates a gRPC client connection for the specified GrpcConnection.
//
// Connection metadata headers are injected into every unary and streaming RPC
// on the returned *grpc.ClientConn via client interceptors, overwriting any
// colliding outgoing metadata keys from per-RPC contexts or caller
// interceptors while preserving unrelated keys. The provided ctx is used only
// for logging during connection setup and does not govern the connection
// lifetime or outgoing RPCs.
//
// Insecure transport credentials are configured by default and can be
// overridden by passing additional grpc.DialOption values in opts.
func Connect(ctx context.Context, connection *gcpb.GrpcConnection, opts ...grpc.DialOption) (*grpc.ClientConn, error) {
	if connection == nil {
		return nil, errNilConnection
	}

	var metadataStrs []string
	kvPairs := make([]string, 0, 2*len(connection.GetMetadata()))
	for _, m := range connection.GetMetadata() {
		metadataStrs = append(metadataStrs, formatHeaderForLog(m.GetKey(), m.GetValue()))
		kvPairs = append(kvPairs, m.GetKey(), m.GetValue())
	}
	log.InfoContextf(ctx, "Connecting to address %q with headers injected by client interceptors: [%s]",
		connection.GetAddress(), strings.Join(metadataStrs, ", "))

	dialOpts := make([]grpc.DialOption, 0, 3+len(opts))
	dialOpts = append(dialOpts, grpc.WithTransportCredentials(insecure.NewCredentials()))
	dialOpts = append(dialOpts, opts...)
	if len(kvPairs) > 0 {
		connMD := metadata.Pairs(kvPairs...)
		// Append after opts so connection interceptors run innermost and overwrite
		// colliding keys set by caller-supplied interceptors.
		dialOpts = append(
			dialOpts,
			grpc.WithChainUnaryInterceptor(func(callCtx context.Context, method string, req, reply any, cc *grpc.ClientConn, invoker grpc.UnaryInvoker, callOpts ...grpc.CallOption) error {
				return invoker(withConnectionMetadata(callCtx, connMD), method, req, reply, cc, callOpts...)
			}),
			grpc.WithChainStreamInterceptor(func(callCtx context.Context, desc *grpc.StreamDesc, cc *grpc.ClientConn, method string, streamer grpc.Streamer, callOpts ...grpc.CallOption) (grpc.ClientStream, error) {
				return streamer(withConnectionMetadata(callCtx, connMD), desc, cc, method, callOpts...)
			}),
		)
	}
	conn, err := grpc.NewClient(connection.GetAddress(), dialOpts...)
	if err != nil {
		return nil, fmt.Errorf("failed to create gRPC client for address %q: %w", connection.GetAddress(), err)
	}

	return conn, nil
}
