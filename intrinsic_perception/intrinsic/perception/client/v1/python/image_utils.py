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

"""Miscellaneous image helper methods."""

from __future__ import annotations

import io
from typing import Optional
from typing import Union

import numpy as np
from PIL import Image

from intrinsic.perception.client.v1.python import _kvstore_utils
from intrinsic.perception.proto.v1 import dimensions_pb2
from intrinsic.perception.proto.v1 import image_buffer_pb2


class Metadata:

  class Keys:
    PIXEL_TYPE = "pixel_type"

  class Values:
    PIXEL_INTENSITY = "INTENSITY"
    PIXEL_DEPTH = "DEPTH"
    PIXEL_POINT = "POINT"
    PIXEL_NORMAL = "NORMAL"


def _image_buffer_pixel_type(
    image_buffer: image_buffer_pb2.ImageBuffer,
) -> Optional[str]:
  pixel_type = image_buffer.pixel_type
  if pixel_type == image_buffer_pb2.PixelType.PIXEL_UNSPECIFIED:
    return None
  elif pixel_type == image_buffer_pb2.PixelType.PIXEL_INTENSITY:
    return Metadata.Values.PIXEL_INTENSITY
  elif pixel_type == image_buffer_pb2.PixelType.PIXEL_DEPTH:
    return Metadata.Values.PIXEL_DEPTH
  elif pixel_type == image_buffer_pb2.PixelType.PIXEL_POINT:
    return Metadata.Values.PIXEL_POINT
  elif pixel_type == image_buffer_pb2.PixelType.PIXEL_NORMAL:
    return Metadata.Values.PIXEL_NORMAL
  else:
    raise ValueError(
        "Pixel type not supported:"
        f" {image_buffer_pb2.PixelType.Name(pixel_type)}."
    )


def _get_image_buffer_pixel_type(
    pixel_type: Optional[str],
) -> image_buffer_pb2.PixelType:
  if pixel_type is None:
    return image_buffer_pb2.PIXEL_UNSPECIFIED
  elif pixel_type == Metadata.Values.PIXEL_INTENSITY:
    return image_buffer_pb2.PIXEL_INTENSITY
  elif pixel_type == Metadata.Values.PIXEL_DEPTH:
    return image_buffer_pb2.PIXEL_DEPTH
  elif pixel_type == Metadata.Values.PIXEL_POINT:
    return image_buffer_pb2.PIXEL_POINT
  elif pixel_type == Metadata.Values.PIXEL_NORMAL:
    return image_buffer_pb2.PIXEL_NORMAL
  else:
    raise ValueError(f"Pixel type not supported: {pixel_type}.")


def _image_buffer_data_type(
    image_buffer: image_buffer_pb2.ImageBuffer,
) -> Union[np.dtype, type[np.generic]]:
  """Returns the data type of the given image buffer."""
  data_type = image_buffer.type
  if data_type == image_buffer_pb2.DataType.TYPE_UINT8:
    return np.uint8
  elif data_type == image_buffer_pb2.DataType.TYPE_UINT16:
    return np.uint16
  elif data_type == image_buffer_pb2.DataType.TYPE_UINT32:
    return np.uint32
  elif data_type == image_buffer_pb2.DataType.TYPE_INT8:
    return np.int8
  elif data_type == image_buffer_pb2.DataType.TYPE_INT16:
    return np.int16
  elif data_type == image_buffer_pb2.DataType.TYPE_INT32:
    return np.int32
  elif data_type == image_buffer_pb2.DataType.TYPE_FLOAT32:
    return np.float32
  elif data_type == image_buffer_pb2.DataType.TYPE_FLOAT64:
    return np.float64
  else:
    raise ValueError(f"Data type not supported: {data_type}.")


def image_buffer_encoding(
    image_buffer: image_buffer_pb2.ImageBuffer,
) -> Optional[str]:
  """Returns the encoding of the given image buffer."""
  encoding = image_buffer.encoding
  if encoding == image_buffer_pb2.ENCODING_UNSPECIFIED:
    return None
  elif encoding == image_buffer_pb2.ENCODING_JPEG:
    return "JPEG"
  elif encoding == image_buffer_pb2.ENCODING_PNG:
    return "PNG"
  elif encoding == image_buffer_pb2.ENCODING_WEBP:
    return "WEBP"
  elif encoding == image_buffer_pb2.ENCODING_YUV420P:
    return "YUV420P"
  else:
    raise ValueError(
        f"Encoding not supported: {image_buffer_pb2.Encoding.Name(encoding)}."
    )


def _get_image_buffer_encoding(
    encoding: Optional[str],
) -> image_buffer_pb2.Encoding:
  """Returns the encoding of the given image buffer."""
  if encoding is None:
    return image_buffer_pb2.ENCODING_UNSPECIFIED
  elif encoding == "JPEG":
    return image_buffer_pb2.ENCODING_JPEG
  elif encoding == "PNG":
    return image_buffer_pb2.ENCODING_PNG
  elif encoding == "WEBP":
    return image_buffer_pb2.ENCODING_WEBP
  elif encoding == "YUV420P":
    return image_buffer_pb2.ENCODING_YUV420P
  else:
    raise ValueError(f"Encoding not supported: {encoding}.")


def _open_readonly_memoryview(
    raw_bytes: _kvstore_utils.ByteBuffer,
) -> memoryview:
  """Validates `raw_bytes` as a C-contiguous, read-only PEP 3118 buffer."""
  try:
    view = memoryview(raw_bytes)
  except TypeError as exc:
    raise TypeError(
        "Expected a read-only bytes-like PEP 3118 buffer, got"
        f" {type(raw_bytes).__name__!r}."
    ) from exc
  try:
    if not view.c_contiguous:
      raise ValueError("Image buffer must be C-contiguous.")
    # Unwrap nested views (e.g. `.toreadonly()` inside `PickleBuffer`) to
    # verify the underlying backing owner is also read-only.
    owner = view.obj
    while isinstance(owner, memoryview):
      owner = owner.obj
    if not view.readonly or owner is None:
      owner_readonly = False
    elif owner is raw_bytes:
      owner_readonly = True
    else:
      try:
        with memoryview(owner) as owner_view:
          owner_readonly = owner_view.readonly
      except TypeError:
        owner_readonly = False
    if not owner_readonly:
      raise TypeError(
          "Expected a read-only PEP 3118 buffer; convert mutable buffers with"
          " bytes(...)."
      )
  except BaseException:
    view.release()
    raise
  return view


def _validate_buffer_nbytes(raw_bytes: _kvstore_utils.ByteBuffer) -> int:
  """Validates `raw_bytes` as a read-only PEP 3118 buffer and returns size."""
  with _open_readonly_memoryview(raw_bytes) as view:
    return view.nbytes


def _image_buffer_decoded(
    image_buffer: image_buffer_pb2.ImageBuffer,
    raw_bytes: _kvstore_utils.ByteBuffer,
) -> np.ndarray:
  """Decodes a validated read-only image buffer into a NumPy array."""
  encoding = image_buffer_encoding(image_buffer)
  pixel_type = _image_buffer_pixel_type(image_buffer)
  if encoding is None:
    array = np.frombuffer(
        raw_bytes, dtype=_image_buffer_data_type(image_buffer)
    )
  elif image_buffer.encoding == image_buffer_pb2.ENCODING_YUV420P:
    raise ValueError(f"Encoding not supported for decoding: {encoding}.")
  else:
    try:
      with (
          io.BytesIO(raw_bytes) as stream,
          Image.open(stream, formats=[encoding]) as pil_image,
      ):
        expected_size = (
            image_buffer.dimensions.cols,
            image_buffer.dimensions.rows,
        )
        if pil_image.size != expected_size:
          raise ValueError(
              f"Decoded image dimensions {pil_image.size} do not match"
              f" ImageBuffer dimensions {expected_size}."
          )
        array = np.asarray(pil_image)
    except (OSError, EOFError, SyntaxError, Image.DecompressionBombError) as e:
      raise ValueError(f"Failed to decode image buffer: {e}") from e
  if pixel_type is not None:
    metadata = (
        array.dtype.metadata.copy() if array.dtype.metadata is not None else {}
    )
    metadata[Metadata.Keys.PIXEL_TYPE] = pixel_type
    array = array.view(np.dtype(array.dtype, metadata=metadata))
  return array


def _effective_num_channels(
    image_buffer: image_buffer_pb2.ImageBuffer,
) -> int:
  """Returns the effective channel count (3 for PIXEL_POINT buffers)."""
  if image_buffer.pixel_type == image_buffer_pb2.PixelType.PIXEL_POINT:
    return 3
  return image_buffer.num_channels


def _image_buffer_shape(
    image_buffer: image_buffer_pb2.ImageBuffer,
    num_channels: int,
) -> Union[tuple[int, int], tuple[int, int, int]]:
  """Returns the shape of the given image buffer."""
  if num_channels == 1:
    return (
        image_buffer.dimensions.rows,
        image_buffer.dimensions.cols,
    )
  return (
      image_buffer.dimensions.rows,
      image_buffer.dimensions.cols,
      num_channels,
  )


def _image_buffer_size(
    image_buffer: image_buffer_pb2.ImageBuffer,
    num_channels: int,
) -> int:
  """Returns the number of elements in the given image buffer."""
  return (
      image_buffer.dimensions.rows * image_buffer.dimensions.cols * num_channels
  )


def serialize_image_buffer(
    image_array: np.ndarray,
    encoding: Optional[str] = None,
    pixel_type: image_buffer_pb2.PixelType = image_buffer_pb2.PixelType.PIXEL_UNSPECIFIED,
    packing_type: image_buffer_pb2.PackingType = image_buffer_pb2.PackingType.PACKING_TYPE_INTERLEAVED,
) -> image_buffer_pb2.ImageBuffer:
  """Serializes image provided as a numpy array to the ImageBuffer proto format.

  Args:
    image_array: The image to serialize.
    encoding: The encoding to use for the image.
    pixel_type: The pixel type of the image. If unspecified, it will be
      retrieved from the metadata of the numpy array type.
    packing_type: The packing type of the image.

  Returns:
    The serialized image buffer proto.

  Raises:
    ValueError: If `image_array.dtype`, `encoding`, or the array metadata
      `pixel_type` is not supported, or if the image array cannot be encoded as
      `encoding`.
  """
  if image_array.dtype == np.uint8:
    data_type = image_buffer_pb2.DataType.TYPE_UINT8
  elif image_array.dtype == np.uint16:
    data_type = image_buffer_pb2.DataType.TYPE_UINT16
  elif image_array.dtype == np.uint32:
    data_type = image_buffer_pb2.DataType.TYPE_UINT32
  elif image_array.dtype == np.int8:
    data_type = image_buffer_pb2.DataType.TYPE_INT8
  elif image_array.dtype == np.int16:
    data_type = image_buffer_pb2.DataType.TYPE_INT16
  elif image_array.dtype == np.int32:
    data_type = image_buffer_pb2.DataType.TYPE_INT32
  elif image_array.dtype == np.float32:
    data_type = image_buffer_pb2.DataType.TYPE_FLOAT32
  elif image_array.dtype == np.float64:
    data_type = image_buffer_pb2.DataType.TYPE_FLOAT64
  else:
    raise ValueError(f"Data type not supported: {image_array.dtype}.")

  proto_encoding = _get_image_buffer_encoding(encoding)
  if proto_encoding == image_buffer_pb2.ENCODING_UNSPECIFIED:
    buffer = image_array.tobytes()
  elif proto_encoding == image_buffer_pb2.ENCODING_YUV420P:
    raise ValueError(f"Encoding not supported for serialization: {encoding}.")
  else:
    try:
      image = Image.fromarray(image_array)
      image_bytes = io.BytesIO()
      image.save(image_bytes, format=encoding)
      buffer = image_bytes.getvalue()
    except (OSError, TypeError) as e:
      raise ValueError(
          f"Could not serialize image array with dtype {image_array.dtype} and"
          f" shape {image_array.shape} as {encoding}: {e}"
      ) from e

  if (
      pixel_type == image_buffer_pb2.PixelType.PIXEL_UNSPECIFIED
      and image_array.dtype.metadata is not None
  ):
    pixel_type = _get_image_buffer_pixel_type(
        image_array.dtype.metadata.get(Metadata.Keys.PIXEL_TYPE)
    )
  if pixel_type == image_buffer_pb2.PixelType.PIXEL_POINT:
    num_channels = 3
  elif len(image_array.shape) == 3:
    num_channels = image_array.shape[2]
  else:
    num_channels = 1

  return image_buffer_pb2.ImageBuffer(
      data=buffer,
      dimensions=dimensions_pb2.Dimensions(
          cols=image_array.shape[1], rows=image_array.shape[0]
      ),
      pixel_type=pixel_type,
      type=data_type,
      encoding=proto_encoding,
      num_channels=num_channels,
      packing_type=packing_type,
  )


def resolve_image_buffer_bytes(
    image: image_buffer_pb2.ImageBuffer,
    pub_sub: Optional[_kvstore_utils.PubSubLike] = None,
    timeout: float = _kvstore_utils.DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
) -> bytes:
  """Returns the encoded or raw byte payload for `image` (inline or KVStore).

  Args:
    image: The `ImageBuffer` proto whose byte payload should be resolved.
    pub_sub: Optional `PubSub` instance used when reading
      `image.buffer_storage_location`. When `None`, a default `pubsub.PubSub()`
      is lazily initialized if needed.
    timeout: Finite, non-negative timeout in seconds when reading external raw
      buffers from `KeyValueStore`.

  Returns:
    The raw or encoded image payload bytes.

  Raises:
    ValueError: If `buffer_storage_location.key` is empty, if
      `buffer_storage_location.{store,key}` contains invalid Zenoh path or
      wildcard/selector characters, if `timeout` is invalid, or if the resolved
      or inline payload is empty.
  """
  if image.HasField("buffer_storage_location"):
    location = image.buffer_storage_location
    _kvstore_utils.validate_literal_key(
        location.key, field_name="buffer_storage_location.key"
    )
    _kvstore_utils.validate_timeout(timeout)
    kv_store = _kvstore_utils.open_kvstore(pub_sub, location.store)
    raw_bytes = _kvstore_utils.kvstore_get_raw(
        kv_store, location.key, timeout=timeout
    )
    if not raw_bytes:
      raise ValueError(
          "No image buffer data found at buffer_storage_location"
          f" (store={location.store!r}, key={location.key!r})."
      )
    return raw_bytes

  if not image.data:
    raise ValueError("No image buffer data provided.")
  return image.data


def resolve_image_buffer_view(
    image: image_buffer_pb2.ImageBuffer,
    pub_sub: _kvstore_utils.PubSubLike | None = None,
    *,
    timeout: float,
) -> _kvstore_utils.ByteBuffer:
  """Returns a read-only PEP 3118 byte buffer for `image`.

  Uses `KeyValueStore.get_raw_buffer` when reading
  `image.buffer_storage_location` to avoid copying raw payloads into `bytes`.

  Args:
    image: The `ImageBuffer` proto whose byte payload should be resolved.
    pub_sub: Optional `PubSub` instance used when reading
      `image.buffer_storage_location`. When `None`, a default `pubsub.PubSub()`
      is lazily initialized if needed.
    timeout: Finite, non-negative timeout in seconds when reading external raw
      buffers from `KeyValueStore`.

  Returns:
    The raw or encoded image payload as a read-only C-contiguous PEP 3118 byte
    buffer (e.g., `pubsub.RawBuffer`, read-only `memoryview`, or `bytes`).

  Raises:
    ValueError: If `buffer_storage_location.key` is empty, if
      `buffer_storage_location.{store,key}` contains invalid Zenoh path or
      wildcard/selector characters, if `timeout` is invalid, if the resolved
      buffer is not C-contiguous, or if the resolved or inline payload is empty.
    TypeError: If the resolved store payload is not a read-only PEP 3118 buffer.
  """
  if image.HasField("buffer_storage_location"):
    location = image.buffer_storage_location
    _kvstore_utils.validate_literal_key(
        value=location.key, field_name="buffer_storage_location.key"
    )
    _kvstore_utils.validate_timeout(timeout)
    kv_store = _kvstore_utils.open_kvstore(
        pub_sub=pub_sub, store=location.store
    )
    raw_buffer = _kvstore_utils.kvstore_get_raw_buffer(
        kv_store=kv_store,
        key=location.key,
        timeout=timeout,
        description="image buffer",
    )
    if _validate_buffer_nbytes(raw_buffer) == 0:
      raise ValueError(
          "No image buffer data found at buffer_storage_location"
          f" (store={location.store!r}, key={location.key!r})."
      )
    return raw_buffer

  if not image.data:
    raise ValueError("No image buffer data provided.")
  return image.data


def deserialize_image_buffer(
    image: image_buffer_pb2.ImageBuffer,
    pub_sub: Optional[_kvstore_utils.PubSubLike] = None,
    timeout: float = _kvstore_utils.DEFAULT_KVSTORE_READ_TIMEOUT_SEC,
    *,
    resolved_bytes: Optional[_kvstore_utils.ByteBuffer] = None,
) -> np.ndarray:
  """Deserializes image from proto format.

  Computes the number of channels per pixel from the total data size, the
  per-channel data type, and the number of pixels, and returns the decoded
  image without mutating `image`. When `image.buffer_storage_location` is set
  instead of inline `image.data`, the raw buffer is fetched zero-copy via
  `resolve_image_buffer_view` from `KeyValueStore`.

  Args:
    image: The serialized image.
    pub_sub: Optional `PubSub` instance used to resolve
      `buffer_storage_location`. When `None`, a default `pubsub.PubSub()` is
      lazily initialized if needed.
    timeout: Timeout in seconds when reading external raw buffers from KVStore.
    resolved_bytes: Optional pre-fetched read-only C-contiguous PEP 3118 byte
      buffer for `image` (`bytes`, read-only `memoryview`, or
      `pubsub.RawBuffer`). When `None`, bytes are resolved from
      `image.buffer_storage_location` or inline `image.data`.

  Returns:
    The unpacked image of size [height, width, num_channels] (or [height, width]
    when single-channel). Unencoded arrays are read-only zero-copy views over
    the backing buffer.

  Raises:
    TypeError: If `resolved_bytes` (or the store payload) is `str`, mutable, or
      not a read-only PEP 3118 buffer.
    ValueError: If no buffer data is present, the buffer is not C-contiguous,
      image dimensions/channels are not positive, external storage
      location/timeout is invalid, the encoding is unsupported or the payload
      cannot be decoded, or the buffer size does not match the declared
      dimensions.
  """
  if resolved_bytes is not None:
    if _validate_buffer_nbytes(resolved_bytes) == 0:
      raise ValueError("No image buffer data provided.")
  elif not image.HasField("buffer_storage_location") and not image.data:
    raise ValueError("No image buffer data provided.")

  rows = image.dimensions.rows
  cols = image.dimensions.cols
  num_channels = _effective_num_channels(image)
  if rows <= 0 or cols <= 0 or num_channels <= 0:
    raise ValueError(
        "Invalid image dimensions:"
        f" rows={rows}, cols={cols}, num_channels={num_channels}."
    )

  raw_bytes = (
      resolve_image_buffer_view(image=image, pub_sub=pub_sub, timeout=timeout)
      if resolved_bytes is None
      else resolved_bytes
  )

  buffer = _image_buffer_decoded(image_buffer=image, raw_bytes=raw_bytes)
  shape = _image_buffer_shape(image, num_channels)
  size = _image_buffer_size(image, num_channels)

  if buffer.size != size:
    raise ValueError(f"Invalid buffer size {buffer.size} != {size}")

  return buffer.reshape(shape)
