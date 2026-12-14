# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Tests for the FakeDataAssetsService."""

import dataclasses
from typing import Sequence

from absl.testing import absltest
from absl.testing import parameterized
from google.protobuf import any_pb2
from google.protobuf import descriptor_pb2
from google.protobuf import empty_pb2
import grpc

from intrinsic.assets.data import fake_data_assets
from intrinsic.assets.data.proto.v1 import data_asset_pb2
from intrinsic.assets.data.proto.v1 import data_assets_pb2
from intrinsic.assets.data.proto.v1 import referenced_data_struct_pb2
from intrinsic.assets.proto import asset_type_pb2
from intrinsic.assets.proto import id_pb2
from intrinsic.assets.proto import metadata_pb2


def _make_empty_data_asset(
    name: str = "data_asset",
) -> data_asset_pb2.DataAsset:
  payload = empty_pb2.Empty()
  payload_any = any_pb2.Any()
  payload_any.Pack(payload)

  return data_asset_pb2.DataAsset(
      data=payload_any,
      file_descriptor_set=descriptor_pb2.FileDescriptorSet(),
      metadata=metadata_pb2.Metadata(
          asset_type=asset_type_pb2.AssetType.ASSET_TYPE_DATA,
          id_version=id_pb2.IdVersion(
              id=id_pb2.Id(package="ai.intrinsic", name=name),
              version="0.0.1",
          ),
      ),
  )


def _make_referenced_data_struct_asset(
    name: str = "data_asset",
) -> data_asset_pb2.DataAsset:
  payload = referenced_data_struct_pb2.ReferencedDataStruct()
  payload_any = any_pb2.Any()
  payload_any.Pack(payload)

  return data_asset_pb2.DataAsset(
      data=payload_any,
      file_descriptor_set=descriptor_pb2.FileDescriptorSet(),
      metadata=metadata_pb2.Metadata(
          asset_type=asset_type_pb2.AssetType.ASSET_TYPE_DATA,
          id_version=id_pb2.IdVersion(
              id=id_pb2.Id(package="ai.intrinsic", name=name),
              version="0.0.1",
          ),
      ),
  )


@dataclasses.dataclass(frozen=True)
class ListDataAssetsTestCase:
  desc: str
  data_assets: Sequence[data_asset_pb2.DataAsset]
  req: data_assets_pb2.ListDataAssetsRequest
  want: data_assets_pb2.ListDataAssetsResponse


@dataclasses.dataclass(frozen=True)
class GetDataAssetTestCase:
  desc: str
  data_assets: Sequence[data_asset_pb2.DataAsset]
  req: data_assets_pb2.GetDataAssetRequest
  want: data_asset_pb2.DataAsset | None = None
  want_error_code: grpc.StatusCode = grpc.StatusCode.OK


_LIST_DATA_ASSETS_TEST_CASES: Sequence[ListDataAssetsTestCase] = [
    ListDataAssetsTestCase(
        desc="no assets",
        data_assets=[],
        req=data_assets_pb2.ListDataAssetsRequest(),
        want=data_assets_pb2.ListDataAssetsResponse(),
    ),
    ListDataAssetsTestCase(
        desc="no assets with filter",
        data_assets=[],
        req=data_assets_pb2.ListDataAssetsRequest(
            strict_filter=data_assets_pb2.DataAssetFilter(
                proto_name="intrinsic_proto.data.v1.DataAsset",
            ),
        ),
        want=data_assets_pb2.ListDataAssetsResponse(),
    ),
    ListDataAssetsTestCase(
        desc="one data asset",
        data_assets=[_make_empty_data_asset()],
        req=data_assets_pb2.ListDataAssetsRequest(),
        want=data_assets_pb2.ListDataAssetsResponse(
            data_assets=[_make_empty_data_asset()]
        ),
    ),
    ListDataAssetsTestCase(
        desc="one data asset with filter",
        data_assets=[_make_empty_data_asset()],
        req=data_assets_pb2.ListDataAssetsRequest(
            strict_filter=data_assets_pb2.DataAssetFilter(
                proto_name="google.protobuf.Empty",
            ),
        ),
        want=data_assets_pb2.ListDataAssetsResponse(
            data_assets=[_make_empty_data_asset()]
        ),
    ),
    ListDataAssetsTestCase(
        desc="two data assets with filter",
        data_assets=[
            _make_empty_data_asset(name="data_asset1"),
            _make_referenced_data_struct_asset(name="data_asset2"),
        ],
        req=data_assets_pb2.ListDataAssetsRequest(
            strict_filter=data_assets_pb2.DataAssetFilter(
                proto_name="intrinsic_proto.data.v1.ReferencedDataStruct",
            ),
        ),
        want=data_assets_pb2.ListDataAssetsResponse(
            data_assets=[_make_referenced_data_struct_asset(name="data_asset2")]
        ),
    ),
]

_GET_DATA_ASSET_TEST_CASES: Sequence[GetDataAssetTestCase] = [
    GetDataAssetTestCase(
        desc="one data asset",
        data_assets=[_make_empty_data_asset()],
        req=data_assets_pb2.GetDataAssetRequest(
            id=id_pb2.Id(package="ai.intrinsic", name="data_asset"),
        ),
        want=_make_empty_data_asset(),
    ),
    GetDataAssetTestCase(
        desc="two data assets",
        data_assets=[
            _make_empty_data_asset(name="data_asset1"),
            _make_referenced_data_struct_asset(name="data_asset2"),
        ],
        req=data_assets_pb2.GetDataAssetRequest(
            id=id_pb2.Id(package="ai.intrinsic", name="data_asset1"),
        ),
        want=_make_empty_data_asset(name="data_asset1"),
    ),
    GetDataAssetTestCase(
        desc="nonexistent asset",
        data_assets=[_make_empty_data_asset()],
        req=data_assets_pb2.GetDataAssetRequest(
            id=id_pb2.Id(package="ai.intrinsic", name="data_asset2"),
        ),
        want_error_code=grpc.StatusCode.NOT_FOUND,
    ),
]


class FakeDataAssetsTest(parameterized.TestCase):

  @parameterized.parameters(*_LIST_DATA_ASSETS_TEST_CASES)
  def test_list_data_assets(self, tc: ListDataAssetsTestCase):
    stub, cleanup = fake_data_assets.FakeDataAssetsService.start_server(
        tc.data_assets
    )

    try:
      got = stub.ListDataAssets(tc.req)
      self.assertEqual(got, tc.want, msg=tc.desc)

      want_metadata_response = data_assets_pb2.ListDataAssetMetadataResponse()
      for da in tc.want.data_assets:
        want_metadata_response.metadata.append(da.metadata)
      got_metadata_response = stub.ListDataAssetMetadata(tc.req)
      self.assertEqual(got_metadata_response, want_metadata_response)
    finally:
      cleanup()

  @parameterized.parameters(*_GET_DATA_ASSET_TEST_CASES)
  def test_get_data_asset(self, tc: GetDataAssetTestCase):
    stub, cleanup = fake_data_assets.FakeDataAssetsService.start_server(
        tc.data_assets
    )

    try:
      if tc.want_error_code != grpc.StatusCode.OK:
        with self.assertRaises(grpc.RpcError) as e:
          stub.GetDataAsset(tc.req)
        self.assertEqual(_get_status_code(e.exception), tc.want_error_code)
      else:
        got = stub.GetDataAsset(tc.req)
        self.assertEqual(got, tc.want, msg=tc.desc)
    finally:
      cleanup()

  def test_stream_referenced_data_is_unimplemented(self):
    stub, cleanup = fake_data_assets.FakeDataAssetsService.start_server([])

    try:
      reader = stub.StreamReferencedData(
          data_assets_pb2.StreamReferencedDataRequest(),
          None,
      )
      with self.assertRaises(grpc.RpcError) as e:
        reader.next()
      self.assertEqual(
          _get_status_code(e.exception), grpc.StatusCode.UNIMPLEMENTED
      )
    finally:
      cleanup()


def _get_status_code(e: grpc.RpcError) -> grpc.StatusCode:
  return e.code()  # pytype: disable=attribute-error


if __name__ == "__main__":
  absltest.main()
