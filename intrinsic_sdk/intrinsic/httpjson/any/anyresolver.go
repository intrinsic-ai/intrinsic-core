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

package any

import (
	"context"
	"errors"
	"fmt"
	"strings"

	"google.golang.org/grpc"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	descriptorpb "google.golang.org/protobuf/types/descriptorpb"
	anypb "google.golang.org/protobuf/types/known/anypb"

	deputils "intrinsic/assets/dependencies/utils"
	rdpb "intrinsic/assets/proto/v1/resolved_dependency_go_proto"
	"intrinsic/util/proto/registryutil"
)

var resolvedDependencyName = (&rdpb.ResolvedDependency{}).ProtoReflect().Descriptor().FullName()

// AnyResolver implements the MessageTypeResolver and ExtensionTypeResolver interfaces.
type AnyResolver struct {
	greedyResolver *GreedyResolver
}

// NewAnyResolver creates and returns a new instance of AnyResolver.
func NewAnyResolver(protoRegistryAddress string) (*AnyResolver, error) {
	protoRegistryResolver, err := NewProtoRegistryResolver(protoRegistryAddress)
	if err != nil {
		return nil, err
	}

	return &AnyResolver{
		greedyResolver: NewGreedyResolver([]Resolver{
			// Try the ProtoRegistry resolver first because it has a unique type url prefix,
			// and it returns NotFound immediately if the URL lacks that prefix.
			protoRegistryResolver,
			// Last result, see if it is already in our global types
			protoregistry.GlobalTypes,
		}),
	}, nil
}

// ExtractResolvedDependency unmarshals configAny using fds and returns the
// singular ResolvedDependency at fieldFullName (e.g.,
// "pkg.MyConfig.intrinsic_runtime" or
// "pkg.MyConfig.http_image_config.intrinsic_runtime"). It returns (nil, nil) if
// configAny is nil or empty (no type URL or value), or if the field, or any
// message on its path, is unset.
func ExtractResolvedDependency(
	configAny *anypb.Any,
	fds *descriptorpb.FileDescriptorSet,
	fieldFullName string,
) (*rdpb.ResolvedDependency, error) {
	if fds == nil {
		return nil, errors.New("fds must not be nil")
	}
	if fieldFullName == "" {
		return nil, errors.New("fieldFullName must not be empty")
	}
	if configAny == nil || (configAny.GetTypeUrl() == "" && len(configAny.GetValue()) == 0) {
		return nil, nil
	}

	types, err := registryutil.NewTypesFromFileDescriptorSet(fds)
	if err != nil {
		return nil, fmt.Errorf("failed to create types from descriptor set: %w", err)
	}

	configMsg, err := anypb.UnmarshalNew(configAny, proto.UnmarshalOptions{Resolver: types})
	if err != nil {
		return nil, fmt.Errorf("failed to unmarshal config: %w", err)
	}

	msg := configMsg.ProtoReflect()
	prefix := string(msg.Descriptor().FullName()) + "."
	if !strings.HasPrefix(fieldFullName, prefix) {
		return nil, fmt.Errorf("config type %q does not match field %q", msg.Descriptor().FullName(), fieldFullName)
	}
	// Resolve the whole path first so schema errors are reported even when a
	// message on the path is unset.
	fields, err := ResolveDependencyFieldPath(msg.Descriptor(), strings.TrimPrefix(fieldFullName, prefix))
	if err != nil {
		return nil, fmt.Errorf("invalid field path %q: %w", fieldFullName, err)
	}
	for _, fd := range fields {
		if !msg.Has(fd) {
			return nil, nil
		}
		msg = msg.Get(fd).Message()
	}

	rawDep, err := proto.Marshal(msg.Interface())
	if err != nil {
		return nil, fmt.Errorf("failed to marshal field %q: %w", fieldFullName, err)
	}
	dep := new(rdpb.ResolvedDependency)
	if err := proto.Unmarshal(rawDep, dep); err != nil {
		return nil, fmt.Errorf("failed to unmarshal ResolvedDependency from %q: %w", fieldFullName, err)
	}
	return dep, nil
}

// ResolveDependencyFieldPath resolves fieldPath, a dot-separated list of field
// names relative to root (e.g., "http_image_config.intrinsic_runtime"). Every
// field on the path must be a singular message field, and the last one must be
// an intrinsic_proto.assets.v1.ResolvedDependency.
func ResolveDependencyFieldPath(root protoreflect.MessageDescriptor, fieldPath string) ([]protoreflect.FieldDescriptor, error) {
	names := strings.Split(fieldPath, ".")
	fields := make([]protoreflect.FieldDescriptor, 0, len(names))
	msg := root
	for _, name := range names {
		fd := msg.Fields().ByName(protoreflect.Name(name))
		if fd == nil {
			return nil, fmt.Errorf("field %q not found on %q", name, msg.FullName())
		}
		if fd.Kind() != protoreflect.MessageKind || fd.IsList() || fd.IsMap() {
			return nil, fmt.Errorf("field %q must be a singular message field", fd.FullName())
		}
		fields = append(fields, fd)
		msg = fd.Message()
	}
	if last := fields[len(fields)-1]; last.Message().FullName() != resolvedDependencyName {
		return nil, fmt.Errorf("field %q must be a singular %q field", last.FullName(), resolvedDependencyName)
	}
	return fields, nil
}

// connectDependency connects to iface using the connection information in dep.
func connectDependency(ctx context.Context, dep *rdpb.ResolvedDependency, iface string, opts ...grpc.DialOption) (*grpc.ClientConn, error) {

	return deputils.ConnectWithRuntimeAssetFallbackForAssetMigrationOnly(ctx, dep, iface, opts...)


}

// FindExtensionByName looks up a extension field by the field's full name.
// Note that this is the full name of the field as determined by
// where the extension is declared and is unrelated to the full name of the
// message being extended.
//
// This returns (nil, NotFound) if not found.
func (a *AnyResolver) FindExtensionByName(field protoreflect.FullName) (protoreflect.ExtensionType, error) {
	return a.greedyResolver.FindExtensionByName(field)
}

// FindExtensionByNumber looks up a extension field by the field number
// within some parent message, identified by full name.
//
// This returns (nil, NotFound) if not found.
func (a *AnyResolver) FindExtensionByNumber(message protoreflect.FullName, field protoreflect.FieldNumber) (protoreflect.ExtensionType, error) {
	return a.greedyResolver.FindExtensionByNumber(message, field)
}

// FindMessageByName looks up a message by its full name.
// E.g., "google.protobuf.Any"
//
// This return (nil, NotFound) if not found.
func (a *AnyResolver) FindMessageByName(message protoreflect.FullName) (protoreflect.MessageType, error) {
	return a.greedyResolver.FindMessageByName(message)
}

// FindMessageByURL looks up a message by a URL identifier.
// See documentation on google.protobuf.Any.type_url for the URL format.
//
// This returns (nil, NotFound) if not found.
func (a *AnyResolver) FindMessageByURL(url string) (protoreflect.MessageType, error) {
	return a.greedyResolver.FindMessageByURL(url)
}
