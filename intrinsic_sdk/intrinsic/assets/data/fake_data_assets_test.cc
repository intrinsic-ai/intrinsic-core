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

#include "intrinsic/assets/data/fake_data_assets.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "internal/testing.h"
#include "intrinsic/assets/data/proto/v1/data_assets.pb.h"
#include "intrinsic/assets/proto/id.pb.h"
#include "intrinsic/assets/proto/metadata.pb.h"
#include "intrinsic/util/status/status_conversion_grpc.h"
#include "protobuf-matchers/protocol-buffer-matchers.h"

namespace intrinsic::assets {
namespace {

using ::absl_testing::StatusIs;
using ::intrinsic_proto::data::v1::DataAsset;
using ::intrinsic_proto::data::v1::GetDataAssetRequest;
using ::intrinsic_proto::data::v1::ListDataAssetMetadataRequest;
using ::intrinsic_proto::data::v1::ListDataAssetMetadataResponse;
using ::intrinsic_proto::data::v1::ListDataAssetsRequest;
using ::intrinsic_proto::data::v1::ListDataAssetsResponse;
using ::intrinsic_proto::data::v1::StreamReferencedDataRequest;
using ::protobuf_matchers::EqualsProto;
using ::testing::IsEmpty;
using ::testing::UnorderedPointwise;

// Helper to create a DataAsset with a given ID.
DataAsset CreateDataAsset(absl::string_view name,
                          absl::string_view package = "ai.intrinsic") {
  DataAsset asset;
  asset.mutable_metadata()->mutable_id_version()->mutable_id()->set_name(name);
  asset.mutable_metadata()->mutable_id_version()->mutable_id()->set_package(
      package);
  asset.mutable_metadata()->set_display_name(absl::StrCat("Asset ", name));
  return asset;
}

TEST(FakeDataAssetsServiceTest, CreateFailsForDuplicateIds) {
  std::vector<DataAsset> assets = {
      CreateDataAsset("asset1"),
      CreateDataAsset("asset1"),
  };
  EXPECT_THAT(FakeDataAssetsService::Create(assets),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsReturnsAllAssets) {
  std::vector<DataAsset> assets = {
      CreateDataAsset("asset1"),
      CreateDataAsset("asset2"),
  };
  ASSERT_OK_AND_ASSIGN(auto service, FakeDataAssetsService::Create(assets));

  grpc::ServerContext context;
  ListDataAssetsRequest request;
  ListDataAssetsResponse response;
  EXPECT_OK(
      ToAbslStatus(service->ListDataAssets(&context, &request, &response)));

  EXPECT_THAT(response.data_assets(),
              UnorderedPointwise(EqualsProto(), assets));
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsFiltersByProtoName) {
  DataAsset asset_1 = CreateDataAsset("id", "ai.intrinsic");
  intrinsic_proto::assets::Id id;
  ASSERT_TRUE(asset_1.mutable_data()->PackFrom(id));

  DataAsset asset_2 = CreateDataAsset("metadata", "ai.intrinsic");
  intrinsic_proto::assets::Metadata metadata;
  ASSERT_TRUE(asset_2.mutable_data()->PackFrom(metadata));

  std::vector<DataAsset> assets = {asset_1, asset_2};
  ASSERT_OK_AND_ASSIGN(auto service, FakeDataAssetsService::Create(assets));

  grpc::ServerContext context;
  ListDataAssetsRequest request;
  ListDataAssetsResponse response;

  // Filter for Id
  request.mutable_strict_filter()->set_proto_name("intrinsic_proto.assets.Id");
  EXPECT_OK(
      ToAbslStatus(service->ListDataAssets(&context, &request, &response)));
  EXPECT_THAT(response.data_assets(),
              UnorderedPointwise(EqualsProto(), {asset_1}));

  // Filter for Metadata
  response.Clear();
  request.mutable_strict_filter()->set_proto_name(
      "intrinsic_proto.assets.Metadata");
  EXPECT_OK(
      ToAbslStatus(service->ListDataAssets(&context, &request, &response)));
  EXPECT_THAT(response.data_assets(),
              UnorderedPointwise(EqualsProto(), {asset_2}));

  // Filter for a non-existent proto
  response.Clear();
  request.mutable_strict_filter()->set_proto_name("google.protobuf.BoolValue");
  EXPECT_OK(
      ToAbslStatus(service->ListDataAssets(&context, &request, &response)));
  EXPECT_THAT(response.data_assets(), IsEmpty());
}

TEST(FakeDataAssetsServiceTest, GetDataAssetReturnsCorrectAsset) {
  DataAsset asset1 = CreateDataAsset("asset1");
  DataAsset asset2 = CreateDataAsset("asset2");
  ASSERT_OK_AND_ASSIGN(auto service,
                       FakeDataAssetsService::Create({asset1, asset2}));

  grpc::ServerContext context;
  GetDataAssetRequest request;
  DataAsset response;

  *request.mutable_id() = asset1.metadata().id_version().id();
  EXPECT_OK(ToAbslStatus(service->GetDataAsset(&context, &request, &response)));
  EXPECT_THAT(response, EqualsProto(asset1));

  *request.mutable_id() = asset2.metadata().id_version().id();
  EXPECT_OK(ToAbslStatus(service->GetDataAsset(&context, &request, &response)));
  EXPECT_THAT(response, EqualsProto(asset2));
}

TEST(FakeDataAssetsServiceTest, GetDataAssetReturnsNotFoundForInvalidId) {
  ASSERT_OK_AND_ASSIGN(
      auto service, FakeDataAssetsService::Create({CreateDataAsset("asset1")}));

  grpc::ServerContext context;
  GetDataAssetRequest request;
  DataAsset response;

  request.mutable_id()->set_name("nonexistent");
  request.mutable_id()->set_package("ai.intrinsic");
  EXPECT_THAT(
      ToAbslStatus(service->GetDataAsset(&context, &request, &response)),
      StatusIs(absl::StatusCode::kNotFound));
}

TEST(FakeDataAssetsServiceTest, ListDataAssetMetadataReturnsAllMetadata) {
  DataAsset asset1 = CreateDataAsset("asset1");
  DataAsset asset2 = CreateDataAsset("asset2");
  ASSERT_OK_AND_ASSIGN(auto service,
                       FakeDataAssetsService::Create({asset1, asset2}));

  grpc::ServerContext context;
  ListDataAssetMetadataRequest request;
  ListDataAssetMetadataResponse response;
  EXPECT_OK(ToAbslStatus(
      service->ListDataAssetMetadata(&context, &request, &response)));

  EXPECT_THAT(response.metadata(),
              UnorderedPointwise(EqualsProto(),
                                 {asset1.metadata(), asset2.metadata()}));
}

TEST(FakeDataAssetsServiceTest, ListDataAssetMetadataFiltersByProtoName) {
  DataAsset asset_1 = CreateDataAsset("id", "ai.intrinsic");
  intrinsic_proto::assets::Id id;
  ASSERT_TRUE(asset_1.mutable_data()->PackFrom(id));

  DataAsset asset_2 = CreateDataAsset("metadata", "ai.intrinsic");
  intrinsic_proto::assets::Metadata metadata;
  ASSERT_TRUE(asset_2.mutable_data()->PackFrom(metadata));

  std::vector<DataAsset> assets = {asset_1, asset_2};
  ASSERT_OK_AND_ASSIGN(auto service, FakeDataAssetsService::Create(assets));

  grpc::ServerContext context;
  ListDataAssetMetadataRequest request;
  ListDataAssetMetadataResponse response;

  // Filter for Id
  request.mutable_strict_filter()->set_proto_name("intrinsic_proto.assets.Id");
  EXPECT_OK(ToAbslStatus(
      service->ListDataAssetMetadata(&context, &request, &response)));
  EXPECT_THAT(response.metadata(),
              UnorderedPointwise(EqualsProto(), {asset_1.metadata()}));

  // Filter for Metadata
  response.Clear();
  request.mutable_strict_filter()->set_proto_name(
      "intrinsic_proto.assets.Metadata");
  EXPECT_OK(ToAbslStatus(
      service->ListDataAssetMetadata(&context, &request, &response)));
  EXPECT_THAT(response.metadata(),
              UnorderedPointwise(EqualsProto(), {asset_2.metadata()}));

  // Filter for a non-existent proto
  response.Clear();
  request.mutable_strict_filter()->set_proto_name("google.protobuf.BoolValue");
  EXPECT_OK(ToAbslStatus(
      service->ListDataAssetMetadata(&context, &request, &response)));
  EXPECT_THAT(response.metadata(), IsEmpty());
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsWithPageSize) {
  DataAsset asset_1 = CreateDataAsset("a", "ai.intrinsic");
  DataAsset asset_2 = CreateDataAsset("b", "ai.intrinsic");
  DataAsset asset_3 = CreateDataAsset("c", "ai.intrinsic");
  ASSERT_OK_AND_ASSIGN(
      auto service, FakeDataAssetsService::Create({asset_1, asset_2, asset_3}));
  auto service_stub = service->NewInternalStub();

  grpc::ClientContext context;
  ListDataAssetsRequest request;
  request.set_page_size(2);
  ListDataAssetsResponse response;
  ASSERT_OK(
      ToAbslStatus(service_stub->ListDataAssets(&context, request, &response)));

  EXPECT_THAT(response.data_assets(),
              ElementsAre(EqualsProto(asset_1), EqualsProto(asset_2)));
  EXPECT_EQ(response.next_page_token(), "ai.intrinsic.b");
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsWithPagination) {
  DataAsset asset_1 = CreateDataAsset("a", "ai.intrinsic");
  DataAsset asset_2 = CreateDataAsset("b", "ai.intrinsic");
  DataAsset asset_3 = CreateDataAsset("c", "ai.intrinsic");
  DataAsset asset_4 = CreateDataAsset("d", "ai.intrinsic");
  ASSERT_OK_AND_ASSIGN(auto service, FakeDataAssetsService::Create(
                                         {asset_1, asset_2, asset_3, asset_4}));
  auto service_stub = service->NewInternalStub();

  // First page
  grpc::ClientContext context1;
  ListDataAssetsRequest request1;
  request1.set_page_size(2);
  ListDataAssetsResponse response1;
  ASSERT_OK(ToAbslStatus(
      service_stub->ListDataAssets(&context1, request1, &response1)));
  EXPECT_THAT(response1.data_assets(),
              ElementsAre(EqualsProto(asset_1), EqualsProto(asset_2)));
  EXPECT_EQ(response1.next_page_token(), "ai.intrinsic.b");

  // Second page
  grpc::ClientContext context2;
  ListDataAssetsRequest request2;
  request2.set_page_size(2);
  request2.set_page_token(response1.next_page_token());
  ListDataAssetsResponse response2;
  ASSERT_OK(ToAbslStatus(
      service_stub->ListDataAssets(&context2, request2, &response2)));
  EXPECT_THAT(response2.data_assets(),
              ElementsAre(EqualsProto(asset_3), EqualsProto(asset_4)));
  EXPECT_TRUE(response2.next_page_token().empty());
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsWithPageTokenAtEnd) {
  DataAsset asset_1 = CreateDataAsset("a", "ai.intrinsic");
  DataAsset asset_2 = CreateDataAsset("b", "ai.intrinsic");
  ASSERT_OK_AND_ASSIGN(auto service,
                       FakeDataAssetsService::Create({asset_1, asset_2}));
  auto service_stub = service->NewInternalStub();

  grpc::ClientContext context;
  ListDataAssetsRequest request;
  request.set_page_size(1);
  request.set_page_token("ai.intrinsic.a");
  ListDataAssetsResponse response;
  ASSERT_OK(
      ToAbslStatus(service_stub->ListDataAssets(&context, request, &response)));

  EXPECT_THAT(response.data_assets(), ElementsAre(EqualsProto(asset_2)));
  EXPECT_TRUE(response.next_page_token().empty());
}

TEST(FakeDataAssetsServiceTest, ListDataAssetsWithInvalidPageToken) {
  DataAsset asset_1 = CreateDataAsset("a", "ai.intrinsic");
  DataAsset asset_2 = CreateDataAsset("c", "ai.intrinsic");
  ASSERT_OK_AND_ASSIGN(auto service,
                       FakeDataAssetsService::Create({asset_1, asset_2}));
  auto service_stub = service->NewInternalStub();

  grpc::ClientContext context;
  ListDataAssetsRequest request;
  request.set_page_size(1);
  request.set_page_token("ai.intrinsic.b");  // Token for a non-existent asset
  ListDataAssetsResponse response;
  ASSERT_OK(
      ToAbslStatus(service_stub->ListDataAssets(&context, request, &response)));

  // Should start from the first asset *after* where "ai.intrinsic.b" would be,
  // which is "ai.intrinsic.c".
  EXPECT_THAT(response.data_assets(), ElementsAre(EqualsProto(asset_2)));
  EXPECT_TRUE(response.next_page_token().empty());
}

TEST(FakeDataAssetsServiceTest, StreamReferencedDataReturnsUnimplemented) {
  ASSERT_OK_AND_ASSIGN(auto service, FakeDataAssetsService::Create({}));

  auto service_stub = service->NewInternalStub();
  grpc::ClientContext context;
  StreamReferencedDataRequest request;
  auto reader = service_stub->StreamReferencedData(&context, request);
  EXPECT_THAT(ToAbslStatus(reader->Finish()),
              StatusIs(grpc::StatusCode::UNIMPLEMENTED));
}

}  // namespace
}  // namespace intrinsic::assets
