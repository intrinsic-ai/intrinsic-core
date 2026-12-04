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

// Package common contains libraries shared across inctl asset instance.
package common

import (
	"fmt"
	"strings"

	"intrinsic/assets/inctl/resolvingmessage"
	"intrinsic/util/proto/protoio"
	"intrinsic/util/proto/registryutil"

	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoregistry"
	"google.golang.org/protobuf/types/known/anypb"
	"google.golang.org/protobuf/types/known/wrapperspb"

	aipb "intrinsic/assets/proto/v1/asset_instances_go_proto"
)

const omittedMessage = "-- omitted, information necessary for decoding is available with --view=full --"

func overwriteAny(m *anypb.Any) {
	if m == nil {
		return
	}
	if err := anypb.MarshalFrom(m, &wrapperspb.StringValue{Value: omittedMessage}, proto.MarshalOptions{}); err != nil {
		m.Reset()
	}
}

// ParseView parses a string into an AssetInstanceView.
func ParseView(viewStr string) (aipb.AssetInstanceView, error) {
	switch strings.ToLower(viewStr) {
	case "basic":
		return aipb.AssetInstanceView_ASSET_INSTANCE_VIEW_BASIC, nil
	case "detail":
		return aipb.AssetInstanceView_ASSET_INSTANCE_VIEW_DETAIL, nil
	case "full":
		return aipb.AssetInstanceView_ASSET_INSTANCE_VIEW_FULL, nil
	case "":
		return aipb.AssetInstanceView_ASSET_INSTANCE_VIEW_UNSPECIFIED, nil
	default:
		return aipb.AssetInstanceView_ASSET_INSTANCE_VIEW_UNSPECIFIED, fmt.Errorf("invalid view %q, must be one of: basic, detail, full", viewStr)
	}
}

// DisplayableInstance overwrites or clears outputs that would be too verbose or cannot be marshaled.
func DisplayableInstance(instance *aipb.AssetInstance) resolvingmessage.TypedMessage[*aipb.AssetInstance] {
	var resolver protoio.Resolver
	if fds := instance.GetMetadata().GetFileDescriptorSet(); fds != nil {
		if r, err := registryutil.NewTypesFromFileDescriptorSet(fds); err == nil {
			resolver = r
		}
		fds.Reset()
	}
	if resolver == nil {
		resolver = protoregistry.GlobalTypes
		overwriteAny(instance.GetConfig().GetService().GetServiceConfig())
		overwriteAny(instance.GetConfig().GetHardwareDevice().GetService().GetServiceConfig())
	}
	return resolvingmessage.NewTyped(resolver, instance)
}
