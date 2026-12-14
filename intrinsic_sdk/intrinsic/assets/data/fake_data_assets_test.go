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

package fakedataassets

import (
	"context"
	"testing"

	"intrinsic/util/proto/descriptor"

	"github.com/google/go-cmp/cmp"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/testing/protocmp"

	dapb "intrinsic/assets/data/proto/v1/data_asset_go_proto"
	daspb "intrinsic/assets/data/proto/v1/data_assets_go_proto"
	rdspb "intrinsic/assets/data/proto/v1/referenced_data_struct_go_proto"
	atpb "intrinsic/assets/proto/asset_type_go_proto"
	idpb "intrinsic/assets/proto/id_go_proto"
	mpb "intrinsic/assets/proto/metadata_go_proto"

	anypb "google.golang.org/protobuf/types/known/anypb"
	emptypb "google.golang.org/protobuf/types/known/emptypb"
)

func TestListDataAssets(t *testing.T) {
	payload := &emptypb.Empty{}
	payloadAny, err := anypb.New(payload)
	if err != nil {
		t.Fatalf("anypb.New(%v) returned unexpected error: %v", payload, err)
	}
	da := &dapb.DataAsset{
		Data:              payloadAny,
		FileDescriptorSet: descriptor.FileDescriptorSetFrom(payload),
		Metadata: &mpb.Metadata{
			AssetType: atpb.AssetType_ASSET_TYPE_DATA,
			IdVersion: &idpb.IdVersion{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset",
				},
			},
		},
	}

	payload2 := &rdspb.ReferencedDataStruct{
		Fields: map[string]*rdspb.Value{
			"foo": {
				Kind: &rdspb.Value_StringValue{
					StringValue: "bar",
				},
			},
		},
	}
	payload2Any, err := anypb.New(payload2)
	if err != nil {
		t.Fatalf("anypb.New(%v) returned unexpected error: %v", payload2, err)
	}
	da2 := &dapb.DataAsset{
		Data:              payload2Any,
		FileDescriptorSet: descriptor.FileDescriptorSetFrom(payload2),
		Metadata: &mpb.Metadata{
			AssetType: atpb.AssetType_ASSET_TYPE_DATA,
			IdVersion: &idpb.IdVersion{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset2",
				},
			},
		},
	}

	tests := []struct {
		desc     string
		das      []*dapb.DataAsset
		req      *daspb.ListDataAssetsRequest
		want     *daspb.ListDataAssetsResponse
		wantCode codes.Code
	}{
		{
			desc: "no assets",
			req:  &daspb.ListDataAssetsRequest{},
			want: &daspb.ListDataAssetsResponse{},
		},
		{
			desc: "no assets with filter",
			req: &daspb.ListDataAssetsRequest{
				StrictFilter: &daspb.DataAssetFilter{
					ProtoName: proto.String("intrinsic_proto.data.v1.DataAsset"),
				},
			},
			want: &daspb.ListDataAssetsResponse{},
		},
		{
			desc: "one data asset",
			das:  []*dapb.DataAsset{da},
			want: &daspb.ListDataAssetsResponse{
				DataAssets: []*dapb.DataAsset{da},
			},
		},
		{
			desc: "one data asset with filter",
			das:  []*dapb.DataAsset{da},
			req: &daspb.ListDataAssetsRequest{
				StrictFilter: &daspb.DataAssetFilter{
					ProtoName: proto.String("google.protobuf.Empty"),
				},
			},
			want: &daspb.ListDataAssetsResponse{
				DataAssets: []*dapb.DataAsset{da},
			},
		},
		{
			desc: "two data assets with filter",
			das:  []*dapb.DataAsset{da, da2},
			req: &daspb.ListDataAssetsRequest{
				StrictFilter: &daspb.DataAssetFilter{
					ProtoName: proto.String("intrinsic_proto.data.v1.ReferencedDataStruct"),
				},
			},
			want: &daspb.ListDataAssetsResponse{
				DataAssets: []*dapb.DataAsset{da2},
			},
		},
	}

	for _, tc := range tests {
		t.Run(tc.desc, func(t *testing.T) {
			ctx := context.Background()
			fake := StartServer(ctx, t, WithDataAssets(tc.das))

			got, err := fake.Client.ListDataAssets(ctx, tc.req)
			if tc.wantCode != codes.OK {
				if err == nil {
					t.Errorf("ListDataAssets(%v) returned no error, want error", tc.req)
				} else if status.Code(err) != tc.wantCode {
					t.Errorf("ListDataAssets(%v) returned error %v, want error code %v", tc.req, err, tc.wantCode)
				}
			} else if err != nil {
				t.Errorf("ListDataAssets(%v) returned unexpected error: %v", tc.req, err)
			} else if diff := cmp.Diff(
				tc.want,
				got,
				protocmp.Transform(),
				protocmp.SortRepeatedFields(&daspb.ListDataAssetsResponse{}, "data_assets"),
				protocmp.IgnoreFields(&daspb.ListDataAssetsResponse{}, "next_page_token"),
			); diff != "" {
				t.Errorf("ListDataAssets(%v) returned unexpected diff (-want +got):\n%s", tc.req, diff)
			}

			wantMetadataResponse := &daspb.ListDataAssetMetadataResponse{}
			for _, da := range tc.want.GetDataAssets() {
				wantMetadataResponse.Metadata = append(wantMetadataResponse.Metadata, da.GetMetadata())
			}
			gotMetadataResponse, err := fake.Client.ListDataAssetMetadata(ctx, &daspb.ListDataAssetMetadataRequest{
				StrictFilter: tc.req.GetStrictFilter(),
				PageSize:     tc.req.GetPageSize(),
				PageToken:    tc.req.GetPageToken(),
			})
			if tc.wantCode != codes.OK {
				if err == nil {
					t.Errorf("ListDataAssetMetadata() returned no error, want error")
				} else if status.Code(err) != tc.wantCode {
					t.Errorf("ListDataAssetMetadata() returned error %v, want error code %v", err, tc.wantCode)
				}
			} else if err != nil {
				t.Errorf("ListDataAssetMetadata() returned unexpected error: %v", err)
			} else if diff := cmp.Diff(
				wantMetadataResponse,
				gotMetadataResponse,
				protocmp.Transform(),
				protocmp.SortRepeatedFields(&daspb.ListDataAssetMetadataResponse{}, "metadata"),
				protocmp.IgnoreFields(&daspb.ListDataAssetMetadataResponse{}, "next_page_token"),
			); diff != "" {
				t.Errorf("ListDataAssetMetadata() returned unexpected diff (-want +got):\n%s", diff)
			}
		})
	}
}

func TestGetDataAsset(t *testing.T) {
	payload := &emptypb.Empty{}
	payloadAny, err := anypb.New(payload)
	if err != nil {
		t.Fatalf("anypb.New(%v) returned unexpected error: %v", payload, err)
	}
	da := &dapb.DataAsset{
		Data:              payloadAny,
		FileDescriptorSet: descriptor.FileDescriptorSetFrom(payload),
		Metadata: &mpb.Metadata{
			AssetType: atpb.AssetType_ASSET_TYPE_DATA,
			IdVersion: &idpb.IdVersion{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset",
				},
			},
		},
	}

	payload2 := &rdspb.ReferencedDataStruct{
		Fields: map[string]*rdspb.Value{
			"foo": {
				Kind: &rdspb.Value_StringValue{
					StringValue: "bar",
				},
			},
		},
	}
	payload2Any, err := anypb.New(payload2)
	if err != nil {
		t.Fatalf("anypb.New(%v) returned unexpected error: %v", payload2, err)
	}
	da2 := &dapb.DataAsset{
		Data:              payload2Any,
		FileDescriptorSet: descriptor.FileDescriptorSetFrom(payload2),
		Metadata: &mpb.Metadata{
			AssetType: atpb.AssetType_ASSET_TYPE_DATA,
			IdVersion: &idpb.IdVersion{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset2",
				},
			},
		},
	}

	tests := []struct {
		desc     string
		das      []*dapb.DataAsset
		req      *daspb.GetDataAssetRequest
		want     *dapb.DataAsset
		wantCode codes.Code
	}{
		{
			desc: "one data asset",
			das:  []*dapb.DataAsset{da},
			req: &daspb.GetDataAssetRequest{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset",
				},
			},
			want: da,
		},
		{
			desc: "two data assets",
			das:  []*dapb.DataAsset{da, da2},
			req: &daspb.GetDataAssetRequest{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset2",
				},
			},
			want: da2,
		},
		{
			desc: "nonexistent asset",
			das:  []*dapb.DataAsset{da},
			req: &daspb.GetDataAssetRequest{
				Id: &idpb.Id{
					Package: "ai.intrinsic",
					Name:    "data_asset2",
				},
			},
			wantCode: codes.NotFound,
		},
	}

	for _, tc := range tests {
		t.Run(tc.desc, func(t *testing.T) {
			ctx := context.Background()
			fake := StartServer(ctx, t, WithDataAssets(tc.das))

			got, err := fake.Client.GetDataAsset(ctx, tc.req)
			if tc.wantCode != codes.OK {
				if err == nil {
					t.Errorf("GetDataAsset(%v) returned no error, want error", tc.req)
				} else if status.Code(err) != tc.wantCode {
					t.Errorf("GetDataAsset(%v) returned error %v, want error code %v", tc.req, err, tc.wantCode)
				}
			} else if err != nil {
				t.Errorf("GetDataAsset(%v) returned unexpected error: %v", tc.req, err)
			} else if diff := cmp.Diff(
				tc.want,
				got,
				protocmp.Transform(),
			); diff != "" {
				t.Errorf("GetDataAsset(%v) returned unexpected diff (-want +got):\n%s", tc.req, diff)
			}
		})
	}
}

func TestStreamReferencedDataIsUnimplemented(t *testing.T) {
	ctx := context.Background()
	fake := StartServer(ctx, t)
	stream, err := fake.Client.StreamReferencedData(ctx, &daspb.StreamReferencedDataRequest{})
	if err != nil {
		t.Fatalf("StreamReferencedData() returned unexpected error: %v", err)
	}
	_, err = stream.Recv()
	if err == nil {
		t.Errorf("StreamReferencedData() returned no error, want error")
	} else if status.Code(err) != codes.Unimplemented {
		t.Errorf("StreamReferencedData() returned error %v, want error code %v", err, codes.Unimplemented)
	}
}
