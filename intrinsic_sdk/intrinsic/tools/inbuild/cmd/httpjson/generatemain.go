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

// Package generatemain contains the entry point for inbuild httpservice generate.
package generatemain

import (
	_ "embed"
	"encoding/base64"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"text/template"

	"github.com/spf13/cobra"
	"google.golang.org/genproto/googleapis/api/annotations"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	descriptorpb "google.golang.org/protobuf/types/descriptorpb"

	fieldmetadatapb "intrinsic/assets/proto/field_metadata_go_proto"
	"intrinsic/httpjson/any"
	"intrinsic/util/proto/descriptor"
	"intrinsic/util/proto/protoio"
)

var (
	flagServiceGoImportPath                         string
	flagGrpcService                                 string
	flagOpenAPIPath                                 string
	flagOutput                                      string
	flagHttpServices                                []string
	flagServiceDescriptorSets                       []string
	flagIncompatibleDisallowInstalledAssetsResolver bool
	flagIntrinsicRuntimeField                       string
	flagConfigDescriptorSets                        []string
	flagConfigDirectDescriptorSet                   string
)

//go:embed templates/main.go.template
var mainTemplateContent string

// GenerateMainCmd creates files for http bridges to services
var GenerateMainCmd *cobra.Command

// The init function establishes command line flags for `inbuild httpjson generatemain`
func init() {
	resetGenerateCommand()
}

// Reset global variables so unit tests don't interfere with each other.
func resetGenerateCommand() {
	GenerateMainCmd = &cobra.Command{
		Use:   "generatemain",
		Short: "Creates a main.go that offers HTTP/JSON endpoints for a gRPC service.",
		Long:  "Creates a main.go that offers HTTP/JSON endpoints for a gRPC service.",
		RunE:  run,
	}

	GenerateMainCmd.Flags().StringVar(&flagServiceGoImportPath, "service_go_importpath", "", "Import path for the generated golang code for a gRPC service. (deprecated: use --http_service)")
	GenerateMainCmd.Flags().StringVar(&flagGrpcService, "grpc_service", "", "Fully qualified name of a gRPC service to bridge. (deprecated: use --http_service)")
	GenerateMainCmd.Flags().StringVar(&flagOpenAPIPath, "openapi_path", "", "Path to a generated OpenAPI specification.")
	GenerateMainCmd.Flags().StringVar(&flagOutput, "output", "main.go", "Name of the golang file to generate.")
	GenerateMainCmd.Flags().StringSliceVar(&flagHttpServices, "http_service", nil, "Mapping of gRPC service FQN and Go proto import path, formatted as <service_fqn>:<import_path>. Can be specified multiple times.")
	GenerateMainCmd.Flags().StringArrayVar(&flagServiceDescriptorSets, "service_descriptor_set", nil, "Path to a binary FileDescriptorSet containing the bridged gRPC service definitions. Required; can be repeated.")
	GenerateMainCmd.Flags().BoolVar(&flagIncompatibleDisallowInstalledAssetsResolver, "incompatible_disallow_installed_assets_resolver", false, "Disallow InstalledAssetsResolver for resolving google.protobuf.Any messages in intrinsic_http_image.")
	GenerateMainCmd.Flags().StringVar(&flagIntrinsicRuntimeField, "intrinsic_runtime_field", "", "Fully qualified path to a singular ResolvedDependency field in the Service Asset's config message (e.g., pkg.MyConfig.intrinsic_runtime or pkg.MyConfig.http_image_config.intrinsic_runtime). Required when an HTTP-annotated (google.api.http) RPC of a bridged service transitively uses google.protobuf.Any (unless --incompatible_disallow_installed_assets_resolver is set). Also set to enable runtime resolution of gRPC error details (google.rpc.Status.details) whose types are not in the bridged service protos or their dependencies: this resolves type.intrinsic.ai/ types via ProtoRegistry (already enabled if an HTTP-annotated RPC uses Any), plus types in installed assets' descriptors when --incompatible_disallow_installed_assets_resolver is not set.")
	GenerateMainCmd.Flags().StringArrayVar(&flagConfigDescriptorSets, "config_descriptor_set", nil, "Path to a binary FileDescriptorSet of config_proto or one of its dependencies. Set together with --intrinsic_runtime_field; can be repeated.")
	GenerateMainCmd.Flags().StringVar(&flagConfigDirectDescriptorSet, "config_direct_descriptor_set", "", "Path to the binary FileDescriptorSet of config_proto's own srcs, which must declare the config message. Set together with --intrinsic_runtime_field.")
}

type HttpServiceMapping struct {
	GrpcService       string
	GoProtoImportPath string
}

func parseDeprecatedServiceFlags() (*HttpServiceMapping, error) {
	if flagGrpcService == "" && flagServiceGoImportPath == "" {
		return nil, nil
	}
	if flagGrpcService == "" || flagServiceGoImportPath == "" {
		return nil, errors.New("both --grpc_service and --service_go_importpath must be specified when using the deprecated flags")
	}

	// Print deprecation warning showing the correct syntax going forward
	fmt.Fprintf(os.Stderr, "WARNING: Flags --grpc_service and --service_go_importpath are deprecated. "+
		"Please use --http_service \"%s:%s\" instead.\n", flagGrpcService, flagServiceGoImportPath)

	return &HttpServiceMapping{
		GrpcService:       flagGrpcService,
		GoProtoImportPath: flagServiceGoImportPath,
	}, nil
}

func parseHttpServiceFlag(entry string) (*HttpServiceMapping, error) {
	parts := strings.SplitN(entry, ":", 2)
	if len(parts) != 2 || parts[0] == "" || parts[1] == "" {
		return nil, fmt.Errorf("invalid --http_service mapping format %q; must be <service_fqn>:<import_path>", entry)
	}
	return &HttpServiceMapping{
		GrpcService:       parts[0],
		GoProtoImportPath: parts[1],
	}, nil
}

func run(cmd *cobra.Command, args []string) error {
	err := validateFlags()
	if err != nil {
		return err
	}

	var services []*HttpServiceMapping

	deprecatedService, err := parseDeprecatedServiceFlags()
	if err != nil {
		return err
	}
	if deprecatedService != nil {
		services = append(services, deprecatedService)
	}

	for _, entry := range flagHttpServices {
		s, err := parseHttpServiceFlag(entry)
		if err != nil {
			return err
		}
		services = append(services, s)
	}

	if len(services) == 0 {
		return errors.New("no services specified: use --http_service or (deprecated) --grpc_service and --service_go_importpath")
	}

	// Check for duplicate service arguments
	seen := make(map[string]bool)
	for _, s := range services {
		key := s.GrpcService + ":" + s.GoProtoImportPath
		if seen[key] {
			return fmt.Errorf("duplicate --http_service argument: %q", key)
		}
		seen[key] = true
	}

	serviceFiles, err := loadDescriptorFiles(flagServiceDescriptorSets)
	if err != nil {
		return fmt.Errorf("failed to load service descriptor sets: %w", err)
	}
	anyUsages, err := findAnyUsageInServices(serviceFiles, services)
	if err != nil {
		return err
	}

	hasConfig := flagIntrinsicRuntimeField != ""
	if len(anyUsages) > 0 && !flagIncompatibleDisallowInstalledAssetsResolver && !hasConfig {
		return fmt.Errorf(
			"HTTP-annotated RPCs use google.protobuf.Any (%s); set config_proto and intrinsic_runtime_field on intrinsic_http_image "+
				"(e.g., embed intrinsic_proto.httpjson.v1.IntrinsicHttpImageConfig in your config message)",
			strings.Join(anyUsages, "; "),
		)
	}

	if hasConfig {
		var requiredInterfaces []string
		if !flagIncompatibleDisallowInstalledAssetsResolver {
			fmt.Fprintln(os.Stderr, "WARNING: Using InstalledAssetsResolver in intrinsic_http_image is deprecated and will be removed. To disable it, set incompatible_disallow_installed_assets_resolver = True on the target or enable the incompatible_disallow_installed_assets_resolver build flag.")
			requiredInterfaces = append(requiredInterfaces, any.InstalledAssetsInterface)
		}
		if err := validateIntrinsicRuntimeField(flagConfigDescriptorSets, flagConfigDirectDescriptorSet, flagIntrinsicRuntimeField, requiredInterfaces); err != nil {
			return err
		}
	}

	fmt.Printf("Generating HTTP/JSON golang binary for %d services...\n", len(services))

	// Read and Base64 encode the OpenAPI spec file
	openAPIBytes, err := os.ReadFile(flagOpenAPIPath)
	if err != nil {
		return fmt.Errorf("failed to read openapi file: %w", err)
	}
	openAPIB64 := base64.StdEncoding.EncodeToString(openAPIBytes)

	// Use all collected information to generate a main file
	useProtoRegistryResolver := len(anyUsages) > 0 || hasConfig
	useInstalledAssetsResolver := hasConfig && !flagIncompatibleDisallowInstalledAssetsResolver
	err = generateMainDotGo(flagOutput, openAPIB64, services, flagIntrinsicRuntimeField, useProtoRegistryResolver, useInstalledAssetsResolver)
	if err != nil {
		return err
	}

	return nil
}

// validateFlags makes sure CLI arguments have usable values.
// It operates on the global flag* variables.
func validateFlags() error {
	if flagOpenAPIPath == "" {
		return errors.New("--openapi_path is required")
	}
	if flagOutput == "" {
		return errors.New("--output is required")
	}
	if len(flagServiceDescriptorSets) == 0 {
		return errors.New("--service_descriptor_set is required")
	}
	hasConfig := flagIntrinsicRuntimeField != ""
	if hasConfig != (len(flagConfigDescriptorSets) > 0) || hasConfig != (flagConfigDirectDescriptorSet != "") {
		return errors.New("--config_descriptor_set, --config_direct_descriptor_set, and --intrinsic_runtime_field must be specified together")
	}

	absPaths, err := makeAbsolutePaths([]string{flagOpenAPIPath, flagOutput})
	if err != nil {
		return fmt.Errorf("failed to resolve absolute paths: %w", err)
	}
	flagOpenAPIPath, flagOutput = absPaths[0], absPaths[1]

	return nil
}

const anyMessageFullName = protoreflect.FullName("google.protobuf.Any")

// loadDescriptorFiles merges the binary FileDescriptorSets at paths into a file registry.
func loadDescriptorFiles(paths []string) (*protoregistry.Files, error) {
	sets := make([]*descriptorpb.FileDescriptorSet, 0, len(paths))
	for _, p := range paths {
		fds := new(descriptorpb.FileDescriptorSet)
		if err := protoio.ReadBinaryProto(p, fds); err != nil {
			return nil, fmt.Errorf("failed to read descriptor set %q: %w", p, err)
		}
		sets = append(sets, fds)
	}
	merged, err := descriptor.MergeFileDescriptorSets(sets)
	if err != nil {
		return nil, fmt.Errorf("failed to merge descriptor sets: %w", err)
	}
	return protodesc.NewFiles(merged)
}

// findAnyUsageInServices inspects every HTTP-annotated RPC on the given gRPC
// services and returns one example path per request or response message that
// transitively contains google.protobuf.Any.
func findAnyUsageInServices(files *protoregistry.Files, services []*HttpServiceMapping) ([]string, error) {
	var usages []string
	for _, s := range services {
		desc, err := files.FindDescriptorByName(protoreflect.FullName(s.GrpcService))
		if err != nil {
			return nil, fmt.Errorf("gRPC service %q not found in service descriptor sets: %w", s.GrpcService, err)
		}
		svcDesc, ok := desc.(protoreflect.ServiceDescriptor)
		if !ok {
			return nil, fmt.Errorf("descriptor %q is not a gRPC service", s.GrpcService)
		}

		methods := svcDesc.Methods()
		for i := 0; i < methods.Len(); i++ {
			method := methods.Get(i)
			opts, ok := method.Options().(*descriptorpb.MethodOptions)
			if !ok || opts == nil || !proto.HasExtension(opts, annotations.E_Http) {
				continue
			}
			if path, found := findAnyInMessage(method.Input()); found {
				usages = append(usages, fmt.Sprintf("%s.%s (request): %s", svcDesc.FullName(), method.Name(), path))
			}
			if path, found := findAnyInMessage(method.Output()); found {
				usages = append(usages, fmt.Sprintf("%s.%s (response): %s", svcDesc.FullName(), method.Name(), path))
			}
		}
	}
	return usages, nil
}

func findAnyInMessage(msg protoreflect.MessageDescriptor) (string, bool) {
	if msg.FullName() == anyMessageFullName {
		return string(anyMessageFullName), true
	}
	visited := map[protoreflect.FullName]bool{msg.FullName(): true}
	if path, found := findAnyInFields(msg.Fields(), visited); found {
		return fmt.Sprintf("%s.%s", msg.FullName(), path), true
	}
	return "", false
}

func findAnyInFields(fields protoreflect.FieldDescriptors, visited map[protoreflect.FullName]bool) (string, bool) {
	for i := 0; i < fields.Len(); i++ {
		f := fields.Get(i)
		if f.Kind() != protoreflect.MessageKind && f.Kind() != protoreflect.GroupKind {
			continue
		}
		targetMsg := f.Message()
		if f.IsMap() {
			valField := f.MapValue()
			if valField.Kind() != protoreflect.MessageKind && valField.Kind() != protoreflect.GroupKind {
				continue
			}
			targetMsg = valField.Message()
		}
		if targetMsg.FullName() == anyMessageFullName {
			return string(f.Name()), true
		}
		if visited[targetMsg.FullName()] {
			continue
		}
		visited[targetMsg.FullName()] = true
		if subPath, found := findAnyInFields(targetMsg.Fields(), visited); found {
			return fmt.Sprintf("%s.%s", f.Name(), subPath), true
		}
	}
	return "", false
}

// configRootMessage returns the root message descriptor for fieldFullName (the
// top-level message whose full name prefixes fieldFullName). It looks up
// resolved descriptors in files (--config_descriptor_set), restricting matches
// to messages declared in configFiles (config_proto's own srcs,
// --config_direct_descriptor_set).
func configRootMessage(files *protoregistry.Files, configFiles *descriptorpb.FileDescriptorSet, fieldFullName string) (protoreflect.MessageDescriptor, error) {
	for _, f := range configFiles.GetFile() {
		fd, err := files.FindFileByPath(f.GetName())
		if err != nil {
			return nil, fmt.Errorf("config proto file %q from --config_direct_descriptor_set is missing from --config_descriptor_set: %w", f.GetName(), err)
		}
		msgs := fd.Messages()
		for i := 0; i < msgs.Len(); i++ {
			if strings.HasPrefix(fieldFullName, string(msgs.Get(i).FullName())+".") {
				return msgs.Get(i), nil
			}
		}
	}
	return nil, fmt.Errorf("intrinsic_runtime_field %q must start with a top-level message declared in config_proto's srcs", fieldFullName)
}

// validateIntrinsicRuntimeField verifies that fieldFullName (e.g.,
// "pkg.MyConfig.intrinsic_runtime" or
// "pkg.MyConfig.http_image_config.intrinsic_runtime") starts at a top-level
// message declared in config_proto's srcs (configDirectFDSPath), resolves to a
// singular intrinsic_proto.assets.v1.ResolvedDependency field, and declares all
// requiredInterfaces in its (intrinsic_proto.assets.field_metadata).dependency
// annotation.
func validateIntrinsicRuntimeField(configFDSPaths []string, configDirectFDSPath, fieldFullName string, requiredInterfaces []string) error {
	files, err := loadDescriptorFiles(configFDSPaths)
	if err != nil {
		return fmt.Errorf("failed to load config descriptor sets: %w", err)
	}
	configFiles := new(descriptorpb.FileDescriptorSet)
	if err := protoio.ReadBinaryProto(configDirectFDSPath, configFiles); err != nil {
		return fmt.Errorf("failed to load config direct descriptor set %q: %w", configDirectFDSPath, err)
	}
	root, err := configRootMessage(files, configFiles, fieldFullName)
	if err != nil {
		return err
	}
	fields, err := any.ResolveDependencyFieldPath(root, strings.TrimPrefix(fieldFullName, string(root.FullName())+"."))
	if err != nil {
		return fmt.Errorf("invalid intrinsic_runtime_field %q: %w", fieldFullName, err)
	}
	fieldDesc := fields[len(fields)-1]

	options, ok := fieldDesc.Options().(*descriptorpb.FieldOptions)
	if !ok || options == nil || !proto.HasExtension(options, fieldmetadatapb.E_FieldMetadata) {
		return fmt.Errorf("intrinsic_runtime_field %q is missing the (intrinsic_proto.assets.field_metadata).dependency annotation", fieldFullName)
	}
	fieldMetadata, ok := proto.GetExtension(options, fieldmetadatapb.E_FieldMetadata).(*fieldmetadatapb.FieldMetadata)
	if !ok || fieldMetadata.GetDependency() == nil {
		return fmt.Errorf("intrinsic_runtime_field %q is missing the (intrinsic_proto.assets.field_metadata).dependency annotation", fieldFullName)
	}

	declared := make(map[string]bool, len(fieldMetadata.GetDependency().GetRequires()))
	for _, req := range fieldMetadata.GetDependency().GetRequires() {
		declared[req] = true
	}

	var missing []string
	for _, iface := range requiredInterfaces {
		if !declared[iface] {
			missing = append(missing, iface)
		}
	}
	if len(missing) > 0 {
		return fmt.Errorf(
			"intrinsic_runtime_field %q is missing required interface(s) in (intrinsic_proto.assets.field_metadata).dependency.requires: %s",
			fieldFullName,
			strings.Join(missing, ", "),
		)
	}
	return nil
}

type ServiceTemplateInfo struct {
	ImportPath  string
	ImportAlias string
	ServiceName string
}

func buildTemplateServices(mappings []*HttpServiceMapping) ([]ServiceTemplateInfo, error) {
	var services []ServiceTemplateInfo
	for i, mapping := range mappings {
		grpcServiceType, err := parseFullyQualifiedName(mapping.GrpcService)
		if err != nil {
			return nil, err
		}
		services = append(services, ServiceTemplateInfo{
			ImportPath:  mapping.GoProtoImportPath,
			ImportAlias: fmt.Sprintf("pb%d", i),
			ServiceName: grpcServiceType.Name,
		})
	}
	return services, nil
}

// Generate output_dir/main.go for the http bridge
func generateMainDotGo(outputPath string, openAPIB64 string, mappings []*HttpServiceMapping, intrinsicRuntimeField string, useProtoRegistryResolver bool, useInstalledAssetsResolver bool) error {
	// Parse the template content
	tmpl, err := template.New("main").Parse(mainTemplateContent)
	if err != nil {
		return err
	}

	services, err := buildTemplateServices(mappings)
	if err != nil {
		return err
	}

	f, err := os.Create(outputPath)
	if err != nil {
		return err
	}
	defer f.Close()

	// Evaluate the template using an anonymous struct with field names matching those expected by the template
	data := struct {
		OpenAPIB64                 string
		Services                   []ServiceTemplateInfo
		IntrinsicRuntimeField      string
		UseProtoRegistryResolver   bool
		UseInstalledAssetsResolver bool
	}{
		OpenAPIB64:                 openAPIB64,
		Services:                   services,
		IntrinsicRuntimeField:      intrinsicRuntimeField,
		UseProtoRegistryResolver:   useProtoRegistryResolver,
		UseInstalledAssetsResolver: useInstalledAssetsResolver,
	}

	return tmpl.Execute(f, data)
}

func makeAbsolutePaths(paths []string) ([]string, error) {
	var absolutePaths []string
	for _, path := range paths {
		absPath, err := filepath.Abs(path)
		if err != nil {
			return nil, err
		}
		absolutePaths = append(absolutePaths, absPath)
	}
	return absolutePaths, nil
}

func parseFullyQualifiedName(fqn string) (*ProtoType, error) {
	// Find the last index of the dot to separate the package from the name
	lastDotIndex := strings.LastIndex(fqn, ".")
	if lastDotIndex == -1 {
		return nil, errors.New("invalid FQN: no dot separator found")
	}

	serviceName := fqn[lastDotIndex+1:]
	packageName := fqn[:lastDotIndex]

	// Handle edge case where string ends in a dot (e.g., "com.example.")
	if serviceName == "" {
		return nil, errors.New("invalid FQN: name component is empty")
	}

	return &ProtoType{
		Name:    serviceName,
		Package: packageName,
	}, nil
}

type ProtoType struct {
	Name    string
	Package string
}

func (pt ProtoType) FullyQualifiedName() string {
	return pt.Package + "." + pt.Name
}
