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

package kv

import (
	"fmt"
	"os"

	"intrinsic/util/proto/descriptor"
	"intrinsic/util/proto/registryutil"

	"github.com/spf13/cobra"
	"google.golang.org/protobuf/encoding/prototext"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	descriptorpb "google.golang.org/protobuf/types/descriptorpb"
	"google.golang.org/protobuf/types/known/anypb"
	"google.golang.org/protobuf/types/known/apipb"
	"google.golang.org/protobuf/types/known/durationpb"
	"google.golang.org/protobuf/types/known/emptypb"
	"google.golang.org/protobuf/types/known/fieldmaskpb"
	"google.golang.org/protobuf/types/known/sourcecontextpb"
	"google.golang.org/protobuf/types/known/structpb"
	"google.golang.org/protobuf/types/known/timestamppb"
	"google.golang.org/protobuf/types/known/typepb"
	"google.golang.org/protobuf/types/known/wrapperspb"
)

// wellKnownFiles lists the standard google.protobuf.* well-known proto files
// bundled into inctl for textproto rendering.
var wellKnownFiles = []protoreflect.FileDescriptor{
	anypb.File_google_protobuf_any_proto,
	apipb.File_google_protobuf_api_proto,
	durationpb.File_google_protobuf_duration_proto,
	emptypb.File_google_protobuf_empty_proto,
	fieldmaskpb.File_google_protobuf_field_mask_proto,
	sourcecontextpb.File_google_protobuf_source_context_proto,
	structpb.File_google_protobuf_struct_proto,
	timestamppb.File_google_protobuf_timestamp_proto,
	typepb.File_google_protobuf_type_proto,
	wrapperspb.File_google_protobuf_wrappers_proto,
}

type renderFlags struct {
	enableTextprotoRendering bool
	descriptorSets           []string
}

func (rf *renderFlags) addFlags(cmd *cobra.Command) {
	cmd.Flags().BoolVar(
		&rf.enableTextprotoRendering,
		"enable_textproto_rendering",
		true,
		"Enables rendering of Any proto values in textproto format.",
	)
	cmd.Flags().StringArrayVar(
		&rf.descriptorSets,
		"descriptor_set",
		nil,
		"Path to a binary-encoded google.protobuf.FileDescriptorSet file. Can be specified multiple times.",
	)
}

func (rf *renderFlags) buildResolver(cmd *cobra.Command) (*protoregistry.Types, error) {
	if !rf.enableTextprotoRendering {
		if len(rf.descriptorSets) > 0 || cmd.Flags().Changed("descriptor_set") {
			return nil, fmt.Errorf("--descriptor_set is not allowed when --enable_textproto_rendering is false")
		}
		return nil, nil
	}
	return newTypeResolver(rf.descriptorSets)
}

// loadDescriptorSets reads and unmarshals binary FileDescriptorSet files from disk.
func loadDescriptorSets(descriptorSetPaths []string) ([]*descriptorpb.FileDescriptorSet, error) {
	userFDSs := make([]*descriptorpb.FileDescriptorSet, 0, len(descriptorSetPaths))
	for _, path := range descriptorSetPaths {
		if path == "" {
			return nil, fmt.Errorf("--descriptor_set path must not be empty")
		}
		raw, err := os.ReadFile(path)
		if err != nil {
			return nil, fmt.Errorf("failed to read --descriptor_set %q: %w", path, err)
		}
		fds := &descriptorpb.FileDescriptorSet{}
		if err := proto.Unmarshal(raw, fds); err != nil {
			return nil, fmt.Errorf("failed to parse --descriptor_set %q as binary FileDescriptorSet: %w", path, err)
		}
		userFDSs = append(userFDSs, fds)
	}
	return userFDSs, nil
}

// buildTypeResolver merges parsed FileDescriptorSets with bundled well-known
// types and populates a dedicated protoregistry.Types.
func buildTypeResolver(userFDSs []*descriptorpb.FileDescriptorSet, descriptorSetPaths []string) (*protoregistry.Types, error) {
	merged := &descriptorpb.FileDescriptorSet{}
	if len(userFDSs) > 0 {
		var err error
		merged, err = descriptor.MergeFileDescriptorSets(
			userFDSs,
			descriptor.WithKeys(descriptorSetPaths),
			descriptor.WithSkipValidation(true),
		)
		if err != nil {
			return nil, fmt.Errorf("failed to merge --descriptor_set files: %w", err)
		}
	}

	present := make(map[string]bool, len(merged.GetFile()))
	for _, f := range merged.GetFile() {
		present[f.GetName()] = true
	}
	for _, wkf := range wellKnownFiles {
		if !present[wkf.Path()] {
			merged.File = append(merged.File, protodesc.ToFileDescriptorProto(wkf))
			present[wkf.Path()] = true
		}
	}

	files, err := protodesc.NewFiles(merged)
	if err != nil {
		return nil, fmt.Errorf("failed to build proto file registry from descriptors: %w", err)
	}
	types := new(protoregistry.Types)
	if err := registryutil.PopulateTypesFromFiles(types, files); err != nil {
		return nil, fmt.Errorf("failed to populate proto type registry: %w", err)
	}
	return types, nil
}

// newTypeResolver builds a dedicated protoregistry.Types populated with the
// descriptors from descriptorSetPaths plus the bundled standard google.protobuf
// well-known types.
func newTypeResolver(descriptorSetPaths []string) (*protoregistry.Types, error) {
	userFDSs, err := loadDescriptorSets(descriptorSetPaths)
	if err != nil {
		return nil, err
	}
	return buildTypeResolver(userFDSs, descriptorSetPaths)
}

// renderAnyAsTextproto attempts to render anyVal (the full google.protobuf.Any
// message) as textproto using resolver. It returns ("", false, nil) if resolver
// is nil or does not contain a descriptor for anyVal's payload type URL.
func renderAnyAsTextproto(anyVal *anypb.Any, resolver *protoregistry.Types) (string, bool, error) {
	if anyVal == nil || resolver == nil || anyVal.GetTypeUrl() == "" {
		return "", false, nil
	}
	if _, err := resolver.FindMessageByURL(anyVal.GetTypeUrl()); err != nil {
		return "", false, nil
	}
	out, err := (prototext.MarshalOptions{
		Multiline: true,
		Indent:    "  ",
		Resolver:  resolver,
	}).Marshal(anyVal)
	if err != nil {
		return "", false, fmt.Errorf("failed to marshal Any (%q) as textproto: %w", anyVal.GetTypeUrl(), err)
	}
	return string(out), true, nil
}
