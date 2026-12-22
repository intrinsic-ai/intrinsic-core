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

// Package view provides a printer.View implementation for Asset catalog proto messages.
package view

import (
	"bytes"
	"errors"
	"fmt"
	"strconv"
	"strings"
	"text/template"
	"time"

	"intrinsic/assets/idutils"
	"intrinsic/assets/inctl/resolvingmessage"
	"intrinsic/assets/typeutils"
	"intrinsic/tools/inctl/util/printer"
	"intrinsic/util/proto/protoio"
	"intrinsic/util/proto/registryutil"

	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	"google.golang.org/protobuf/runtime/protoiface"
	"google.golang.org/protobuf/types/descriptorpb"
	"google.golang.org/protobuf/types/dynamicpb"

	acpb "intrinsic/assets/catalog/proto/v1/asset_catalog_go_proto"
	assettagpb "intrinsic/assets/proto/asset_tag_go_proto"
	atypepb "intrinsic/assets/proto/asset_type_go_proto"
	idpb "intrinsic/assets/proto/id_go_proto"
)

// TableConfig returns a printer.Option configuring a tabular printer with
// printer.DefaultTableConfig and the provided columns.
func TableConfig(columns ...string) printer.Option {
	return func(ot printer.OutputType, p any) error {
		if err := printer.WithTableConfig(printer.DefaultTableConfig, columns...)(ot, p); err != nil {
			return err
		}
		return printer.WithHeaderOverride(headerName)(ot, p)
	}
}

// headerName translates column identifiers into clean, uppercase table headers.
func headerName(name string) string {
	switch name {
	case "id":
		return "ID"
	case "version":
		return "VERSION"
	case "default":
		return "DEFAULT"
	case "org_private":
		return "ORG PRIVATE"
	case "update_time":
		return "UPDATE TIME"
	default:
		return strings.ToUpper(printer.PrettyHeaderColumn(name))
	}
}

type assetView struct {
	resolvingmessage.TypedMessage[*acpb.Asset]
}

func resolverForAsset(asset *acpb.Asset) protoio.Resolver {
	if fds := asset.GetMetadata().GetFileDescriptorSet(); len(fds.GetFile()) > 0 {
		if r, err := registryutil.NewTypesFromFileDescriptorSet(fds); err == nil {
			return unresolvedAnyResolver{r}
		}
	}
	return unresolvedAnyResolver{registryutil.EmptyResolver}
}

// Of wraps the given Asset proto message in a printer.View.
func Of(asset *acpb.Asset) printer.View {
	if asset == nil {
		return &assetView{}
	}
	return &assetView{
		TypedMessage: resolvingmessage.NewTyped(resolverForAsset(asset), asset),
	}
}

func (v *assetView) asset() *acpb.Asset {
	if v.TypedMessage == nil {
		return nil
	}
	return v.Typed()
}

// MarshalJSON delegates JSON marshalling to protojson using the asset's resolver.
//
// An Any whose type the resolver does not know is printed unexpanded, as its type URL and its
// base64-encoded payload.
//
// NOTE: That is not compliant protojson output, since "@value" is not a field of the Any's actual
// type. It is still better than failing to print the Asset or clearing the payload.
func (v *assetView) MarshalJSON() ([]byte, error) {
	if v.asset() == nil {
		return []byte("null"), nil
	}
	return v.TypedMessage.MarshalJSON()
}

// unresolvedAnyResolver resolves the Any type URLs that the wrapped Resolver does not know as
// unresolvedAnyType, so that protojson prints such an Any unexpanded instead of failing.
type unresolvedAnyResolver struct {
	protoio.Resolver
}

func (r unresolvedAnyResolver) FindMessageByURL(url string) (protoreflect.MessageType, error) {
	mt, err := r.Resolver.FindMessageByURL(url)
	if errors.Is(err, protoregistry.NotFound) {
		return unresolvedAnyType, nil
	}
	return mt, err
}

// unresolvedAnyType is a message type that stands in for the unknown type of an Any payload.
//
// Unmarshaling into a message of this type does not parse the input. It stores the input verbatim
// in the message's only field, unresolved_value, which protojson then prints base64-encoded under
// the key "@value".
var unresolvedAnyType = newUnresolvedAnyType()

func newUnresolvedAnyType() protoreflect.MessageType {
	fd, err := protodesc.NewFile(&descriptorpb.FileDescriptorProto{
		Name:    proto.String("intrinsic/assets/inctl/catalog/view/unresolved_any.proto"),
		Package: proto.String("intrinsic_proto.inctl"),
		// proto2 gives the field explicit presence, so that an empty payload is printed too.
		Syntax: proto.String("proto2"),
		MessageType: []*descriptorpb.DescriptorProto{{
			Name: proto.String("UnresolvedAny"),
			Field: []*descriptorpb.FieldDescriptorProto{{
				Name:     proto.String("unresolved_value"),
				Number:   proto.Int32(1),
				Label:    descriptorpb.FieldDescriptorProto_LABEL_OPTIONAL.Enum(),
				Type:     descriptorpb.FieldDescriptorProto_TYPE_BYTES.Enum(),
				JsonName: proto.String("@value"),
			}},
		}},
	}, nil)
	if err != nil {
		panic(fmt.Sprintf("invalid UnresolvedAny descriptor: %v", err))
	}
	return unresolvedAnyMessageType{dynamicpb.NewMessageType(fd.Messages().Get(0))}
}

type unresolvedAnyMessageType struct {
	protoreflect.MessageType
}

func (t unresolvedAnyMessageType) New() protoreflect.Message {
	return unresolvedAnyMessage{t.MessageType.New()}
}

type unresolvedAnyMessage struct {
	protoreflect.Message
}

func (m unresolvedAnyMessage) Interface() protoreflect.ProtoMessage { return m }

func (m unresolvedAnyMessage) ProtoReflect() protoreflect.Message { return m }

// ProtoMethods overrides unmarshaling to store the input instead of parsing it.
func (m unresolvedAnyMessage) ProtoMethods() *protoiface.Methods {
	return &protoiface.Methods{
		Unmarshal: func(in protoiface.UnmarshalInput) (protoiface.UnmarshalOutput, error) {
			field := in.Message.Descriptor().Fields().ByName("unresolved_value")
			in.Message.Set(field, protoreflect.ValueOfBytes(bytes.Clone(in.Buf)))
			return protoiface.UnmarshalOutput{}, nil
		},
	}
}

func idFromProto(id *idpb.Id) string {
	if id.GetPackage() == "" && id.GetName() == "" {
		return ""
	}
	return idutils.IDFromProtoUnchecked(id)
}

func idVersionFromProto(iv *idpb.IdVersion) string {
	if iv.GetId().GetPackage() == "" && iv.GetId().GetName() == "" {
		return iv.GetVersion()
	}
	if iv.GetVersion() == "" {
		return idFromProto(iv.GetId())
	}
	return idutils.IDVersionFromProtoUnchecked(iv)
}

func formatAssetTag(tag assettagpb.AssetTag) string {
	switch tag {
	case assettagpb.AssetTag_ASSET_TAG_CAMERA:
		return "Camera"
	case assettagpb.AssetTag_ASSET_TAG_GRIPPER:
		return "Gripper"
	case assettagpb.AssetTag_ASSET_TAG_SUBPROCESS:
		return "Subprocess"
	case assettagpb.AssetTag_ASSET_TAG_ARM:
		return "Arm"
	default:
		s := strings.TrimPrefix(tag.String(), "ASSET_TAG_")
		return printer.Capitalize(strings.ToLower(s))
	}
}

// Tabulated converts the asset into row values corresponding to the requested columns.
func (v *assetView) Tabulated(columns []string) []string {
	res := make([]string, len(columns))
	for i, col := range columns {
		res[i] = v.value(col)
	}
	return res
}

func (v *assetView) value(col string) string {
	asset := v.asset()
	if asset == nil {
		return ""
	}
	md := asset.GetMetadata()
	switch strings.ToLower(strings.ReplaceAll(col, "-", "_")) {
	case "id":
		return idFromProto(md.GetIdVersion().GetId())
	case "version":
		return md.GetIdVersion().GetVersion()
	case "display_name", "name":
		return md.GetDisplayName()
	case "default":
		if rm := asset.GetReleaseMetadata(); rm != nil {
			return strconv.FormatBool(rm.GetDefault())
		}
		return "false"
	case "org_private":
		if rm := asset.GetReleaseMetadata(); rm != nil {
			return strconv.FormatBool(rm.GetOrgPrivate())
		}
		return "false"
	case "update_time":
		if t := md.GetUpdateTime(); t != nil {
			return t.AsTime().Format(time.RFC3339)
		}
		return ""
	default:
		return ""
	}
}

func indent(spaces int, s string) string {
	if s == "" {
		return ""
	}
	prefix := strings.Repeat(" ", spaces)
	var res []string
	for _, line := range strings.Split(s, "\n") {
		if line != "" {
			res = append(res, prefix+line)
		} else {
			res = append(res, "")
		}
	}
	return strings.Join(res, "\n")
}

type releaseTemplateData struct {
	Default    bool
	OrgPrivate bool
}

type assetTemplateData struct {
	ID              string
	Version         string
	DisplayName     string
	Type            string
	Vendor          string
	Tag             string
	UpdateTime      string
	Description     string
	ReleaseNotes    string
	Provides        []string
	ReleaseMetadata *releaseTemplateData
}

var assetTmpl = template.Must(template.New("asset").Funcs(template.FuncMap{
	"indent": indent,
	"containsNewline": func(s string) bool {
		return strings.Contains(s, "\n")
	},
}).Parse(
	`{{- with .ID }}
ID:           {{ . }}
{{- end }}
{{- with .Version }}
Version:      {{ . }}
{{- end }}
{{- with .DisplayName }}
Display Name: {{ . }}
{{- end }}
{{- with .Type }}
Type:         {{ . }}
{{- end }}
{{- with .Vendor }}
Vendor:       {{ . }}
{{- end }}
{{- with .Tag }}
Asset Tag:    {{ . }}
{{- end }}
{{- with .UpdateTime }}
Update Time:  {{ . }}
{{- end }}
{{- with .Description }}
{{- if containsNewline . }}
Description:
{{ indent 2 . }}
{{- else }}
Description:  {{ . }}
{{- end }}
{{- end }}
{{- with .ReleaseNotes }}
{{- if containsNewline . }}
Release Notes:
{{ indent 2 . }}
{{- else }}
Release Notes:
  {{ . }}
{{- end }}
{{- end }}
{{- with .Provides }}
Provides:
{{- range . }}
  - {{ . }}
{{- end }}
{{- end }}
{{- with .ReleaseMetadata }}
Release:
  Default:     {{ .Default }}
  Org Private: {{ .OrgPrivate }}
{{- end }}
`))

// String formats the Asset as a structured, human-readable text presentation.
func (v *assetView) String() string {
	asset := v.asset()
	if asset == nil {
		return ""
	}

	data := assetTemplateData{}
	md := asset.GetMetadata()
	if md != nil {
		data.ID = idFromProto(md.GetIdVersion().GetId())
		data.Version = md.GetIdVersion().GetVersion()
		data.DisplayName = md.GetDisplayName()
		if md.GetAssetType() != atypepb.AssetType_ASSET_TYPE_UNSPECIFIED {
			data.Type = typeutils.AssetTypeDisplayName(md.GetAssetType())
		}
		data.Vendor = md.GetVendor().GetDisplayName()
		if md.GetAssetTag() != assettagpb.AssetTag_ASSET_TAG_UNSPECIFIED {
			data.Tag = formatAssetTag(md.GetAssetTag())
		}
		if md.GetUpdateTime() != nil {
			data.UpdateTime = md.GetUpdateTime().AsTime().Format(time.RFC3339)
		}
		data.Description = md.GetDocumentation().GetDescription()
		data.ReleaseNotes = md.GetReleaseNotes()
		for _, p := range md.GetProvides() {
			if uri := p.GetUri(); uri != "" {
				data.Provides = append(data.Provides, uri)
			}
		}
	}

	if rm := asset.GetReleaseMetadata(); rm != nil {
		data.ReleaseMetadata = &releaseTemplateData{
			Default:    rm.GetDefault(),
			OrgPrivate: rm.GetOrgPrivate(),
		}
	}

	var sb strings.Builder
	if err := assetTmpl.Execute(&sb, data); err != nil {
		return fmt.Sprintf("Error executing template: %v", err)
	}

	return strings.TrimSpace(sb.String())
}
