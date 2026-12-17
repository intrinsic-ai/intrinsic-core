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

// Package clienthelpers provides useful constants and helper functions for working with the
// content-addressable storage service.
package clienthelpers

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"hash"
	"hash/crc32"
	"io"
	"os"
	"slices"
	"strings"
	"sync/atomic"
	"time"

	backoff "github.com/cenkalti/backoff/v4"
	"go.opencensus.io/trace"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	casgrpcpb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"
	caspb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"
)

// DefaultUploadChunkSize is a recommended size of content to be included into one stream request.
//
// Why 1 MiB? https://cloud.google.com/blog/products/gcp/optimizing-your-cloud-storage-performance-google-cloud-performance-atlas
// suggests that 1 MB+ is a good chunk size.
const DefaultUploadChunkSize = 1 * 1024 * 1024

var crc32Castagnoli = crc32.MakeTable(crc32.Castagnoli)

// NewChecksummer returns a checksummer that should be used for checksumming the content sent to the
// content-addressable storage service. See https://cloud.google.com/storage/docs/hashes-etags#crc32c.
func NewChecksummer() hash.Hash32 {
	return crc32.New(crc32Castagnoli)
}

// Get is a convenience function that retrieves an object from CAS and writes the bytes to the
// provided writer. If an error is returned from the CAS service, it is passed down unwrapped so
// that clients can check for the canonical error code.
func Get(ctx context.Context, casClient casgrpcpb.ContentAddressableStorageServiceClient, objectID string, w io.Writer) error {
	ctx, span := trace.StartSpan(ctx, "clienthelpers.Get")
	defer span.End()

	ctx, cancel := context.WithCancel(ctx)
	defer cancel()

	req := &caspb.GetRequest{ObjectId: objectID}
	stream, err := casClient.Get(ctx, req)
	if err != nil {
		return fmt.Errorf("creating stream for %q: %w", req, err)
	}

	checksummer := NewChecksummer()
	for {
		checksummer.Reset()
		res, err := stream.Recv()
		if err == io.EOF {
			break
		} else if err != nil {
			return err
		}
		content := res.GetChecksummedData().GetContent()
		if _, err := checksummer.Write(content); err != nil {
			return fmt.Errorf("could not checksum content: %w", err)
		}
		if clientCRC, serverCRC := checksummer.Sum32(), res.GetChecksummedData().GetCrc32C(); clientCRC != serverCRC {
			return fmt.Errorf("checksum mismatch: client computed 0x%08x, server computed 0x%08x", clientCRC, serverCRC)
		}
		n, err := w.Write(content)
		if err != nil {
			return fmt.Errorf("could not write data: %w", err)
		}
		if n != len(content) {
			return fmt.Errorf("content write mismatch, wrote %d bytes, got %d from server", n, len(content))
		}
	}
	return nil
}

// DownloadOption configures GetResumableReader.
type DownloadOption interface {
	applyDownloadOption(*downloadOptions)
}

// UploadOption configures GetResumableWriter.
type UploadOption interface {
	applyUploadOption(*uploadOptions)
}

// Option configures both GetResumableReader and GetResumableWriter.
type Option interface {
	DownloadOption
	UploadOption
}

type downloadOptionFunc func(*downloadOptions)

func (f downloadOptionFunc) applyDownloadOption(o *downloadOptions) { f(o) }

type uploadOptionFunc func(*uploadOptions)

func (f uploadOptionFunc) applyUploadOption(o *uploadOptions) { f(o) }

type commonOptionFunc func(*commonOptions)

func (f commonOptionFunc) applyDownloadOption(o *downloadOptions) { f(&o.commonOptions) }

func (f commonOptionFunc) applyUploadOption(o *uploadOptions) { f(&o.commonOptions) }

// commonOptions are shared by downloads and uploads.
type commonOptions struct {
	casClient       casgrpcpb.ContentAddressableStorageServiceClient
	maxRetries      uint64
	infiniteRetries bool
	initialBackoff  time.Duration
	maxBackoff      time.Duration
}

type downloadOptions struct {
	commonOptions
	offset int64
}

func defaultDownloadOptions() *downloadOptions {
	return &downloadOptions{
		maxRetries:     5,
		initialBackoff: 100 * time.Millisecond,
		maxBackoff:     2 * time.Second,
	}
}

// WithCASClient configures the CAS service client. It is required.
func WithCASClient(casClient casgrpcpb.ContentAddressableStorageServiceClient) Option {
	return commonOptionFunc(func(o *commonOptions) {
		o.casClient = casClient
	})
}

// WithOffset configures the starting byte offset for the download.
// Defaults to 0 if not specified.
func WithOffset(offset int64) DownloadOption {
	return downloadOptionFunc(func(o *downloadOptions) {
		o.offset = offset
	})
}

// WithMaxRetries configures the maximum number of consecutive retries upon transient errors.
// For downloads, the retry budget is reset after every received chunk of data. For uploads, it is
// reset whenever the server acknowledges new bytes.
func WithMaxRetries(retries uint64) Option {
	return commonOptionFunc(func(o *commonOptions) {
		o.maxRetries = retries
		o.infiniteRetries = false
	})
}

// WithInfiniteRetries configures retrying upon transient errors indefinitely until the caller's
// context is done.
func WithInfiniteRetries() Option {
	return commonOptionFunc(func(o *commonOptions) {
		o.infiniteRetries = true
		o.maxRetries = 0
	})
}

// WithRetryBackoff configures the initial and maximum exponential backoff duration.
func WithRetryBackoff(initial, max time.Duration) Option {
	return commonOptionFunc(func(o *commonOptions) {
		o.initialBackoff = initial
		o.maxBackoff = max
	})
}

func (o *commonOptions) backoff(ctx context.Context) backoff.BackOff {
	b := backoff.NewExponentialBackOff(
		backoff.WithInitialInterval(o.initialBackoff),
		backoff.WithMaxInterval(o.maxBackoff),
	)

	var bo backoff.BackOff = b
	if o.infiniteRetries {
		// Disable the default 15-minute MaxElapsedTime so the caller's context
		// is the sole authority for total timeout.
		b.MaxElapsedTime = 0
	} else {
		bo = backoff.WithMaxRetries(b, o.maxRetries)
	}
	return backoff.WithContext(bo, ctx)
}

func isRetriable(err error) bool {
	st := status.Convert(err)
	switch st.Code() {
	case codes.Unavailable, codes.DeadlineExceeded, codes.ResourceExhausted, codes.Aborted:
		return true
	case codes.Internal:
		// Proxies/load balancers (e.g. Envoy/GCLB) send HTTP/2 RST_STREAM(INTERNAL_ERROR) when a
		// backend pod dies or drops a stream, which grpc-go surfaces as codes.Internal.
		return strings.Contains(st.Message(), "RST_STREAM")
	}
	return false
}

var (
	_ io.ReadCloser = (*ResumableReader)(nil)
	_ io.WriterTo   = (*ResumableReader)(nil)
)

// ResumableReader streams an object from CAS starting at a given byte offset,
// verifying CRC32C checksums per chunk and automatically retrying transient
// gRPC errors with exponential backoff from the latest read offset.
// If the server does not implement GetRange and the starting offset is 0, it
// falls back to Get.
//
// Callers must call [ResumableReader.Close] when done to release the underlying
// gRPC stream resources. ResumableReader is not safe for concurrent use.
type ResumableReader struct {
	// [io.Reader]'s Read doesn't accept a context but we need to propagate it to
	// [ResumableReader.pull] to refill [ResumableReader.buf].
	ctx        context.Context
	cancelFunc context.CancelCauseFunc
	span       *trace.Span
	// contains remaining data unread from the most recently pulled chunk of the object.
	buf         []byte
	checksummer hash.Hash32
	objectID    string
	// tracks the current byte offset in the CAS object
	offset    int64
	casClient casgrpcpb.ContentAddressableStorageServiceClient
	// not all servers implement GetRange. useGet makes [ResumableReader] fall back to Get.
	// It is only supported for a download from 0 offset.
	useGet  bool
	backoff backoff.BackOff
	err     error

	streamGet      casgrpcpb.ContentAddressableStorageService_GetClient
	streamGetRange casgrpcpb.ContentAddressableStorageService_GetRangeClient
}

// WriteTo implements [io.WriterTo] to optimize io.Copy
// by getting rid of an intermediate buffer during the copy.
func (r *ResumableReader) WriteTo(w io.Writer) (int64, error) {
	var totalWritten int64

	for {
		if r.ctx.Err() != nil {
			return totalWritten, context.Cause(r.ctx)
		}

		for len(r.buf) == 0 {
			if err := r.pull(); err != nil {
				// io.EOF indicates the entire stream has been written; per the io.WriterTo
				// and io.Copy contracts, normal completion returns a nil error.
				if err == io.EOF {
					return totalWritten, nil
				}
				return totalWritten, err
			}
		}

		n, err := w.Write(r.buf)
		if n < 0 || n > len(r.buf) {
			if err != nil {
				return totalWritten, err
			}
			return totalWritten, fmt.Errorf(
				"invalid write count: writer reported %d bytes written for %d-byte buffer",
				n, len(r.buf),
			)
		}
		r.buf = r.buf[n:]
		r.offset += int64(n)
		totalWritten += int64(n)
		if err != nil {
			return totalWritten, err
		}

		if len(r.buf) > 0 {
			return totalWritten, fmt.Errorf(
				"%w: wrote %d of %d bytes",
				io.ErrShortWrite, n, n+len(r.buf),
			)
		}
	}
}

// Close implements [io.ReadCloser].
func (r *ResumableReader) Close() error {
	r.cancelFunc(os.ErrClosed)
	r.span.End()
	return nil
}

// Read implements [io.ReadCloser].
func (r *ResumableReader) Read(p []byte) (int, error) {
	if r.ctx.Err() != nil {
		return 0, context.Cause(r.ctx)
	}

	if len(p) == 0 {
		return 0, nil
	}

	// pull() is called in the loop to make sure r.buf is filled.
	for len(r.buf) == 0 {
		if err := r.pull(); err != nil {
			return 0, err
		}
	}

	n := copy(p, r.buf)
	r.buf = r.buf[n:]
	r.offset += int64(n)

	return n, nil
}

// pull pulls the next chunk from the Get/GetRange stream and puts it into
// r.buf.
func (r *ResumableReader) pull() error {
	if r.err != nil {
		return r.err
	}

	r.err = backoff.Retry(func() error {
		if err := r.open(); err != nil {
			return err
		}

		var data *caspb.ChecksummedData

		if !r.useGet {
			resp, err := r.streamGetRange.Recv()
			switch {
			case status.Code(err) == codes.Unimplemented && r.offset == 0:
				r.streamGetRange = nil
				r.useGet = true
				if err := r.open(); err != nil {
					return err
				}
			case err != nil:
				// it will be reinitialized in [ResumableReader.open] before retrying
				r.streamGetRange = nil
				if isRetriable(err) {
					return err
				}
				return backoff.Permanent(err)
			case resp.GetChunkOffset() != r.offset:
				return backoff.Permanent(
					fmt.Errorf("unexpected chunk offset: got %d, want %d", resp.GetChunkOffset(), r.offset),
				)
			default:
				data = resp.GetChecksummedData()
			}
		}

		if r.useGet {
			resp, err := r.streamGet.Recv()
			if err != nil {
				// it will be reinitialized in [ResumableReader.open] before retrying
				r.streamGet = nil
				// It is retriable only for 0 offset. Otherwise, the data will be overwritten.
				if isRetriable(err) && r.offset == 0 {
					return err
				}

				return backoff.Permanent(err)
			}

			data = resp.GetChecksummedData()
		}

		r.checksummer.Reset()
		if _, err := r.checksummer.Write(data.GetContent()); err != nil {
			return backoff.Permanent(fmt.Errorf("error calculating checksum: %w", err))
		}

		if clientCRC, serverCRC := r.checksummer.Sum32(), data.GetCrc32C(); clientCRC != serverCRC {
			return backoff.Permanent(
				fmt.Errorf("checksum mismatch: client computed 0x%08x, server computed 0x%08x", clientCRC, serverCRC),
			)
		}

		r.buf = data.GetContent()

		return nil
	}, r.backoff)

	if r.ctx.Err() != nil {
		r.err = context.Cause(r.ctx)
	}

	return r.err
}

// open opens the stream to read data from.
// If the stream is already opened, it's a no-op.
func (r *ResumableReader) open() error {
	if r.useGet {
		if r.streamGet != nil {
			return nil
		}
		if r.offset != 0 {
			return backoff.Permanent(fmt.Errorf("cannot open Get stream at non-zero offset %d", r.offset))
		}

		req := &caspb.GetRequest{
			ObjectId: r.objectID,
		}
		stream, err := r.casClient.Get(r.ctx, req)
		if err != nil {
			if isRetriable(err) {
				return err
			}
			return backoff.Permanent(err)
		}
		r.streamGet = stream
		return nil
	}

	if r.streamGetRange != nil {
		return nil
	}

	req := &caspb.GetRangeRequest{
		ObjectId:   r.objectID,
		ReadOffset: r.offset,
	}
	stream, err := r.casClient.GetRange(r.ctx, req)
	if err != nil {
		if status.Code(err) == codes.Unimplemented && r.offset == 0 {
			r.useGet = true
			return r.open()
		}
		if isRetriable(err) {
			return err
		}
		return backoff.Permanent(err)
	}

	r.streamGetRange = stream
	return nil
}

// GetResumableReader returns a [ResumableReader] configured to read objectID
// starting at byte 0 (or at the offset configured via [WithOffset]).
// Callers must provide a CAS client via [WithCASClient].
// The underlying gRPC stream is opened lazily on the first call to Read or
// WriteTo; any error returned by the CAS service is passed down unwrapped so
// callers can inspect status.Code(err).
func GetResumableReader(
	ctx context.Context,
	objectID string,
	opts ...DownloadOption,
) (*ResumableReader, error) {
	defaultOpts := defaultDownloadOptions()
	for _, o := range opts {
		o.applyDownloadOption(defaultOpts)
	}

	if defaultOpts.casClient == nil {
		return nil, status.Error(codes.InvalidArgument, "CAS client must not be nil")
	}

	if defaultOpts.offset < 0 {
		return nil, status.Error(codes.InvalidArgument, "offset must be >= 0")
	}

	ctx, span := trace.StartSpan(ctx, "clienthelpers.GetResumableReader")
	childCtx, cancel := context.WithCancelCause(ctx)

	return &ResumableReader{
		ctx:         childCtx,
		cancelFunc:  cancel,
		span:        span,
		objectID:    objectID,
		offset:      defaultOpts.offset,
		backoff:     defaultOpts.backoff(childCtx),
		casClient:   defaultOpts.casClient,
		checksummer: NewChecksummer(),
	}, nil
}

// GetAsProto is a convenience function that retrieves an object from CAS and then unmarshals the
// bytes to the provided [proto.Message] type T. If an error is returned from the CAS service, it is
// passed down unwrapped so that clients can check for the canonical error code.
func GetAsProto[T proto.Message](ctx context.Context, casClient casgrpcpb.ContentAddressableStorageServiceClient, objectID string) (T, error) {
	ctx, span := trace.StartSpan(ctx, "blobstorage.GetAsProto")
	defer span.End()

	var nilT T
	buf := new(bytes.Buffer)
	if err := Get(ctx, casClient, objectID, buf); err != nil {
		return nilT, err
	}

	var res T
	res = res.ProtoReflect().New().Interface().(T)
	if err := proto.Unmarshal(buf.Bytes(), res); err != nil {
		return nilT, fmt.Errorf("could not unmarshal bytes to type %T: %w", res, err)
	}
	return res, nil
}

// Create is a convenience function that reads from the provided reader object and writes these
// bytes to CAS. This function returns the object ID and an error. In case an error is returned
// from the CAS service, it is passed down unwrapped so that clients can check for the canonical
// error code.
func Create(ctx context.Context, casClient casgrpcpb.ContentAddressableStorageServiceClient, r io.Reader, chunkSize int64) (string, error) {
	ctx, span := trace.StartSpan(ctx, "clienthelpers.Create")
	defer span.End()

	if chunkSize <= 0 {
		return "", status.Errorf(codes.InvalidArgument, "chunkSize must be > 0, got %d", chunkSize)
	}
	var err error
	ctx, cancel := context.WithCancelCause(ctx)
	defer func() { cancel(err) }()

	stream, err := casClient.Create(ctx)
	if err != nil {
		return "", err
	}
	checksummer := NewChecksummer()
	buf := make([]byte, chunkSize)
	for {
		checksummer.Reset()

		n, readerErr := io.ReadFull(r, buf)
		if readerErr != io.EOF && readerErr != io.ErrUnexpectedEOF && readerErr != nil {
			err = fmt.Errorf("could not read from reader: %w", readerErr)
			return "", err
		}
		if n == 0 {
			break
		}
		content := buf[:n]
		if _, err = checksummer.Write(content); err != nil {
			err = fmt.Errorf("could not checksum buf: %w", err)
			return "", err
		}
		req := &caspb.CreateRequest{
			ChecksummedData: &caspb.ChecksummedData{
				Content: content,
				Crc32C:  proto.Uint32(checksummer.Sum32()),
			},
		}
		if err = stream.Send(req); err != nil {
			return "", stream.RecvMsg(nil)
		}
		if readerErr == io.EOF || readerErr == io.ErrUnexpectedEOF {
			break
		}
	}
	res, err := stream.CloseAndRecv()
	if err != nil {
		return "", fmt.Errorf("closing stream: %w", err)
	}
	return res.GetObjectId(), nil
}

// CreateFromProto is a convenience function that takes a [proto.Message], marshals it to the wire
// format, and writes these bytes to CAS. This function returns the object ID and an error. In case
// an error is returned from the CAS service, it is passed down unwrapped so that clients can check
// for the canonical error code.
func CreateFromProto(ctx context.Context, casClient casgrpcpb.ContentAddressableStorageServiceClient, msg proto.Message, chunkSize int64) (string, error) {
	ctx, span := trace.StartSpan(ctx, "clienthelpers.CreateFromProto")
	defer span.End()

	if msg == nil {
		return "", fmt.Errorf("nil proto message provided")
	}

	d, err := proto.Marshal(msg)
	if err != nil {
		return "", fmt.Errorf("could not marshal proto: %w", err)
	}

	r := bytes.NewReader(d)
	return Create(ctx, casClient, r, chunkSize)
}

const (
	// DefaultUploadBufferSize is the default size of the buffer that [ResumableWriter] uses to
	// keep bytes that the server has not acknowledged yet. The buffer is double-buffered across
	// two halves of bufferSize/2 (8 MiB): while the server persists and acknowledges the first
	// half, the caller keeps writing into the second half without blocking. Cloud CAS persists
	// at most about once per second per stream (due to GCS's ~1 write/s per-object limit on
	// upload metadata), so 16 MiB caps sustained throughput at ~8 MiB/s while keeping per-upload
	// memory modest. Callers on faster links can raise this via [WithBufferSize].
	DefaultUploadBufferSize = 16 << 20 // 16 MiB

	// minUploadBufferSize (2 bytes) is the smallest buffer for which bufferSize/2 >= 1, ensuring
	// both halves (chunkSize and flushInterval) are at least 1 byte so the writer can double-buffer
	// flushes and always make progress.
	minUploadBufferSize = 2 // 2 bytes

	// defaultMaxStreamDuration is shorter than the 30-minute request timeout of the cloud CAS
	// routes (requestTimeout in
	// google3/intrinsic/storage/content_addressable_storage/templates/content_addressable_storage-routes.yaml)
	// so that a stream is restarted gracefully before the proxy cuts it.
	defaultMaxStreamDuration = 25 * time.Minute
)

type uploadOptions struct {
	commonOptions
	bufferSize         int
	expectedObjectSize *int64
	uploadID           string
	maxStreamDuration  time.Duration
}

// defaultUploadOptions returns the default options for resumable uploads. After a failed stream,
// the server may hold the upload lease for up to 15 seconds. The default retry budget covers
// about 30 seconds of backoff without progress, which outlasts the lease.
func defaultUploadOptions() *uploadOptions {
	return &uploadOptions{
		maxRetries:        10,
		initialBackoff:    500 * time.Millisecond,
		maxBackoff:        5 * time.Second,
		bufferSize:        DefaultUploadBufferSize,
		maxStreamDuration: defaultMaxStreamDuration,
	}
}

// WithBufferSize sets the maximum number of bytes that [ResumableWriter] keeps in memory until
// the server acknowledges them. The writer asks the server to persist data every bufferSize/2
// bytes, and the server persists data at most about once per second per stream. Therefore, the
// upload throughput is limited to about bufferSize/2 per second. Defaults to
// [DefaultUploadBufferSize].
func WithBufferSize(bufferSize int) UploadOption {
	return uploadOptionFunc(func(o *uploadOptions) {
		o.bufferSize = bufferSize
	})
}

// WithExpectedObjectSize sets the total size of the object in bytes. The server rejects the
// upload if the written size differs.
func WithExpectedObjectSize(size int64) UploadOption {
	return uploadOptionFunc(func(o *uploadOptions) {
		o.expectedObjectSize = &size
	})
}

// WithUploadID resumes an existing upload session instead of starting a new one. Use
// [ResumableWriter.Offset] to find out from which byte of the object to continue writing.
func WithUploadID(uploadID string) UploadOption {
	return uploadOptionFunc(func(o *uploadOptions) {
		o.uploadID = uploadID
	})
}

// WithMaxStreamDuration sets the duration after which [ResumableWriter] replaces a WriteObject
// stream with a new one. It must be shorter than any timeout that proxies between the client and
// the server apply to a single request. Defaults to 25 minutes.
func WithMaxStreamDuration(d time.Duration) UploadOption {
	return uploadOptionFunc(func(o *uploadOptions) {
		o.maxStreamDuration = d
	})
}

func (o *uploadOptions) validate() error {
	if o.casClient == nil {
		return status.Error(codes.InvalidArgument, "CAS client must not be nil")
	}
	if o.bufferSize < minUploadBufferSize {
		return status.Errorf(codes.InvalidArgument, "buffer size must be >= %d, got %d", minUploadBufferSize, o.bufferSize)
	}
	if o.expectedObjectSize != nil && *o.expectedObjectSize < 0 {
		return status.Errorf(codes.InvalidArgument, "expected object size must be >= 0, got %d", *o.expectedObjectSize)
	}
	if o.maxStreamDuration <= 0 {
		return status.Errorf(codes.InvalidArgument, "max stream duration must be > 0, got %v", o.maxStreamDuration)
	}
	return nil
}

func (o *uploadOptions) newBackoff() backoff.BackOff {
	b := backoff.NewExponentialBackOff(
		backoff.WithInitialInterval(o.initialBackoff),
		backoff.WithMaxInterval(o.maxBackoff),
	)
	// The retry budget is governed by maxRetries and the caller's context only.
	b.MaxElapsedTime = 0
	if o.infiniteRetries {
		return b
	}
	return backoff.WithMaxRetries(b, o.maxRetries)
}

// uploadChunk is a part of the data written to a [ResumableWriter].
type uploadChunk struct {
	// offset of the first byte of data in the object.
	offset int64
	data   []byte
	// sealed chunks are complete and can be sent. Their data is never modified, because gRPC may
	// use a message after Send returns.
	sealed bool
}

func (c *uploadChunk) end() int64 {
	return c.offset + int64(len(c.data))
}

// writeObjectStream is a single WriteObject stream and the goroutine receiving its responses.
type writeObjectStream struct {
	stream   casgrpcpb.ContentAddressableStorageService_WriteObjectClient
	cancel   context.CancelFunc
	openedAt time.Time

	// persisted is the highest persisted size received from the server.
	persisted atomic.Int64
	// acks receives a value whenever persisted may have changed.
	acks chan struct{}
	// done is closed when the receiving goroutine exits.
	done chan struct{}
	// err and objectID must only be read after done is closed. err is nil if the stream ended
	// with OK.
	err      error
	objectID string
}

func (s *writeObjectStream) receive() {
	defer close(s.done)
	for {
		resp, err := s.stream.Recv()
		if errors.Is(err, io.EOF) {
			return
		}
		if err != nil {
			s.err = err
			return
		}
		if p := resp.GetPersistedSize(); p > s.persisted.Load() {
			s.persisted.Store(p)
		}
		if id := resp.GetObjectId(); id != "" {
			s.objectID = id
		}
		select {
		case s.acks <- struct{}{}:
		default:
		}
	}
}

var _ io.WriteCloser = (*ResumableWriter)(nil)

// ResumableWriter uploads an object to CAS using the resumable upload API. It keeps the bytes
// that the server has not acknowledged yet in a bounded buffer and, if a WriteObject stream
// fails, resumes the upload from the persisted size reported by the server. Write blocks while
// the buffer is full.
//
// [ResumableWriter.Close] finalizes the object; afterwards, [ResumableWriter.ObjectID] returns
// its ID. Callers must always call Close, also after an error, to release the stream and its
// receiving goroutine. To abandon an upload without finalizing it, cancel the context passed to
// [GetResumableWriter] and call Close. The bytes the server received stay persisted, so the
// upload can be resumed later with [WithUploadID].
//
// If the server does not implement the resumable upload API, ResumableWriter falls back to
// Create. In this case, a failure cannot be recovered from.
//
// ResumableWriter is not safe for concurrent use; this includes calling [ResumableWriter.Offset]
// while Write or Close runs. Cancelling the context is safe at any time.
type ResumableWriter struct {
	ctx       context.Context
	cancel    context.CancelFunc
	span      *trace.Span
	casClient casgrpcpb.ContentAddressableStorageServiceClient
	opts      *uploadOptions
	backoff   backoff.BackOff
	// chunkSize is the maximum size of the data in a single request.
	chunkSize int
	// flushInterval is the number of sent bytes after which a flush is requested.
	flushInterval int64

	uploadID string
	// fallback is used instead of the resumable upload API if the server doesn't implement it.
	fallback *createUploader

	// chunks contain the bytes in [bufStart, written). Only the last chunk can be unsealed.
	chunks []*uploadChunk
	// sendIdx is the index of the first chunk that has not been sent on the current stream.
	sendIdx int
	// bufStart is the highest persisted size known to the writer.
	bufStart int64
	// written is the offset after the last byte written by the caller.
	written int64
	// sent is the offset after the last byte sent on the current stream.
	sent int64
	// lastFlush is the offset at which the last flush was requested on the current stream.
	lastFlush int64
	stream    *writeObjectStream

	finishing bool
	objectID  string
	closed    bool
	// err is a permanent error. Once set, all further calls fail with it.
	err error
}

// GetResumableWriter returns a [ResumableWriter] that uploads a new object to CAS.
// Callers must provide a CAS client via [WithCASClient].
//
// Unless [WithUploadID] is given, it starts a new upload session; [ResumableWriter.UploadID]
// returns its ID, which can be stored to resume the upload later. With [WithUploadID], it
// resumes the given session: the caller must continue writing the object from
// [ResumableWriter.Offset]. If that session was already finalized, [ResumableWriter.ObjectID]
// returns the object ID right away.
//
// Errors returned by the CAS service are passed down unwrapped so that callers can check the
// canonical error code. If the upload session is lost (for example, because it expired) or the
// server lost bytes that the writer no longer holds, the writer fails with codes.DataLoss: the
// caller must restart the upload from byte 0 with a new writer.
func GetResumableWriter(ctx context.Context, opts ...UploadOption) (*ResumableWriter, error) {
	o := defaultUploadOptions()
	for _, opt := range opts {
		opt.applyUploadOption(o)
	}
	if err := o.validate(); err != nil {
		return nil, err
	}

	ctx, span := trace.StartSpan(ctx, "clienthelpers.ResumableWriter")
	ctx, cancel := context.WithCancel(ctx)
	w := &ResumableWriter{
		ctx:           ctx,
		cancel:        cancel,
		span:          span,
		casClient:     o.casClient,
		opts:          o,
		backoff:       o.newBackoff(),
		chunkSize:     min(DefaultUploadChunkSize, o.bufferSize/2),
		flushInterval: int64(o.bufferSize / 2),
	}

	var err error
	if o.uploadID != "" {
		err = w.resumeSession(o.uploadID)
	} else {
		err = w.startSession()
	}
	if err != nil {
		cancel()
		span.End()
		return nil, err
	}
	// The retries of the initial RPC don't count against the budget of the upload.
	w.backoff.Reset()
	return w, nil
}

// UploadID returns the ID of the upload session. It is empty if the writer fell back to Create.
func (w *ResumableWriter) UploadID() string {
	return w.uploadID
}

// Offset returns the offset in the object of the next byte to be written. When resuming an
// upload with [WithUploadID], the caller must continue writing the object from this offset.
func (w *ResumableWriter) Offset() int64 {
	return w.written
}

// ObjectID returns the ID of the uploaded object. It is empty until [ResumableWriter.Close]
// succeeds, unless a resumed upload session was already finalized.
func (w *ResumableWriter) ObjectID() string {
	return w.objectID
}

// Write implements [io.Writer]. It blocks while the buffer of unacknowledged bytes is full.
func (w *ResumableWriter) Write(p []byte) (int, error) {
	if w.closed {
		return 0, os.ErrClosed
	}
	if w.err != nil {
		return 0, w.err
	}
	if w.ctx.Err() != nil {
		return 0, w.fail(w.ctxErr())
	}
	if w.finalized() {
		return 0, w.fail(status.Errorf(codes.FailedPrecondition, "upload session %q is already finalized as %q", w.uploadID, w.objectID))
	}
	if exp := w.opts.expectedObjectSize; exp != nil && w.written+int64(len(p)) > *exp {
		return 0, w.fail(status.Errorf(codes.InvalidArgument, "object size %d exceeds expected size %d", w.written+int64(len(p)), *exp))
	}
	if w.fallback != nil {
		n, err := w.fallback.write(w.ctx, p)
		w.written += int64(n)
		if err != nil {
			return n, w.fail(err)
		}
		return n, nil
	}

	sendAndWait := func() error {
		if err := w.trySendPending(false); err != nil {
			return err
		}
		for len(p) > 0 && w.bufferFull() {
			if err := w.waitForAck(); err != nil {
				return err
			}
			if err := w.consumeAcks(); err != nil {
				return err
			}
		}
		return nil
	}

	var n int
	for len(p) > 0 {
		k := w.appendData(p)
		p = p[k:]
		n += k
		if err := w.withRecovery(sendAndWait); err != nil {
			return n, w.fail(err)
		}
	}
	return n, nil
}

// Close implements [io.Closer]. It sends the remaining bytes, finalizes the object and waits for
// its ID. Close releases all resources even if it fails.
func (w *ResumableWriter) Close() error {
	if w.closed {
		return w.err
	}
	w.closed = true
	if err := w.finish(); err != nil {
		w.fail(err)
	}
	w.closeStream()
	if w.fallback != nil {
		w.fallback.abort()
	}
	w.chunks = nil
	w.cancel()
	w.span.End()
	return w.err
}

func (w *ResumableWriter) finish() error {
	if w.err != nil {
		return w.err
	}
	if w.ctx.Err() != nil {
		// Don't finalize an upload that the caller abandoned.
		return w.ctxErr()
	}
	if w.finalized() {
		return nil
	}
	if exp := w.opts.expectedObjectSize; exp != nil && w.written != *exp {
		return status.Errorf(codes.InvalidArgument, "object size %d doesn't match expected size %d", w.written, *exp)
	}
	if w.fallback != nil {
		id, err := w.fallback.close(w.ctx)
		if err != nil {
			return err
		}
		w.objectID = id
		return nil
	}
	if n := len(w.chunks); n > 0 {
		w.chunks[n-1].sealed = true
	}
	w.finishing = true
	return w.withRecovery(func() error { return w.trySendPending(true) })
}

func (w *ResumableWriter) fail(err error) error {
	if w.err == nil {
		if w.ctx.Err() != nil {
			err = w.ctxErr()
		}
		w.err = err
	}
	// Cancelling the stream makes the server persist all received bytes and release the upload
	// lease, so that the upload can be resumed later.
	w.closeStream()
	if w.fallback != nil {
		w.fallback.abort()
	}
	w.chunks = nil
	return w.err
}

// ctxErr returns the error for a done context. The code is Canceled or DeadlineExceeded, and the
// message is the cancellation cause, which may be set by the caller.
func (w *ResumableWriter) ctxErr() error {
	code := status.FromContextError(w.ctx.Err()).Code()
	return status.Error(code, context.Cause(w.ctx).Error())
}

// finalized reports whether the upload session has already been finalized on the server.
func (w *ResumableWriter) finalized() bool {
	return w.objectID != ""
}

func (w *ResumableWriter) bufferFull() bool {
	unacknowledged := w.written - w.bufStart
	return unacknowledged >= int64(w.opts.bufferSize)
}

// sealedEnd returns the offset after the last byte that may have been sent.
func (w *ResumableWriter) sealedEnd() int64 {
	if n := len(w.chunks); n > 0 && !w.chunks[n-1].sealed {
		return w.chunks[n-1].offset
	}
	return w.written
}

// appendData copies as much of p into the buffer as fits and returns the number of copied bytes.
func (w *ResumableWriter) appendData(p []byte) int {
	unacknowledged := w.written - w.bufStart
	room := int64(w.opts.bufferSize) - unacknowledged
	if room <= 0 || len(p) == 0 {
		return 0
	}
	var tail *uploadChunk
	if n := len(w.chunks); n > 0 && !w.chunks[n-1].sealed {
		tail = w.chunks[n-1]
	} else {
		tail = &uploadChunk{offset: w.written, data: make([]byte, 0, w.chunkSize)}
		w.chunks = append(w.chunks, tail)
	}
	k := int(min(int64(len(p)), room, int64(w.chunkSize-len(tail.data))))
	tail.data = append(tail.data, p[:k]...)
	tail.sealed = len(tail.data) == w.chunkSize
	w.written += int64(k)
	return k
}

// dropPersisted discards the buffered bytes before offset p, which the server has persisted.
func (w *ResumableWriter) dropPersisted(p int64) {
	if p <= w.bufStart {
		return
	}
	i := 0
	for i < len(w.chunks) && w.chunks[i].end() <= p {
		i++
	}
	w.chunks = slices.Delete(w.chunks, 0, i)
	w.sendIdx = max(0, w.sendIdx-i)
	if len(w.chunks) > 0 && w.chunks[0].offset < p {
		chunk := w.chunks[0]
		chunk.data = chunk.data[p-chunk.offset:]
		chunk.offset = p
	}
	w.bufStart = p
	// The server made progress, so the upload is not stuck.
	w.backoff.Reset()
}

// resetTo prepares the writer to send all bytes from the persisted size p on a new stream.
func (w *ResumableWriter) resetTo(p int64) error {
	if p < w.bufStart {
		return status.Errorf(codes.DataLoss, "upload session %q has %d persisted bytes, but the bytes before %d were already discarded; restart the upload", w.uploadID, p, w.bufStart)
	}
	if p > w.sealedEnd() {
		return status.Errorf(codes.DataLoss, "upload session %q has %d persisted bytes, but only %d bytes were sent", w.uploadID, p, w.sealedEnd())
	}
	w.dropPersisted(p)
	w.sent = p
	w.lastFlush = p
	w.sendIdx = 0
	return nil
}

// consumeAcks discards the buffered bytes acknowledged on the current stream.
func (w *ResumableWriter) consumeAcks() error {
	if w.stream == nil {
		return nil
	}
	p := w.stream.persisted.Load()
	if p > w.sent {
		return status.Errorf(codes.DataLoss, "server acknowledged %d bytes, but only %d bytes were sent", p, w.sent)
	}
	w.dropPersisted(p)
	return nil
}

func (w *ResumableWriter) startSession() error {
	var resp *casgrpcpb.StartResumableWriteResponse
	err := w.retryUnary(func() error {
		var err error
		resp, err = w.casClient.StartResumableWrite(w.ctx, &casgrpcpb.StartResumableWriteRequest{
			ObjectSize: w.opts.expectedObjectSize,
		})
		return err
	})
	if err != nil {
		// TODO: (b/592159894) remove the fallback to Create once Resumable Upload is implemented on every CAS server
		if status.Code(err) == codes.Unimplemented {
			w.fallback = &createUploader{casClient: w.casClient, chunkSize: w.chunkSize}
			return nil
		}
		return err
	}
	w.uploadID = resp.GetUploadId()
	return nil
}

func (w *ResumableWriter) queryWriteStatus() (*casgrpcpb.QueryWriteStatusResponse, error) {
	var resp *casgrpcpb.QueryWriteStatusResponse
	err := w.retryUnary(func() error {
		var err error
		resp, err = w.casClient.QueryWriteStatus(w.ctx, &casgrpcpb.QueryWriteStatusRequest{UploadId: w.uploadID})
		return err
	})
	return resp, err
}

func (w *ResumableWriter) resumeSession(uploadID string) error {
	w.uploadID = uploadID
	resp, err := w.queryWriteStatus()
	if err != nil {
		return err
	}
	p := resp.GetPersistedSize()
	if exp := w.opts.expectedObjectSize; exp != nil {
		if p > *exp {
			return status.Errorf(codes.InvalidArgument, "upload session %q has %d persisted bytes, more than the expected object size %d", uploadID, p, *exp)
		}
		if resp.GetObjectId() != "" && p != *exp {
			return status.Errorf(codes.InvalidArgument, "upload session %q was finalized with %d bytes, but the expected object size is %d", uploadID, p, *exp)
		}
	}
	w.bufStart, w.written, w.sent, w.lastFlush = p, p, p, p
	w.objectID = resp.GetObjectId()
	return nil
}

// retryUnary calls op until it succeeds, fails with a non-retriable error or the retry budget is
// exhausted.
func (w *ResumableWriter) retryUnary(op func() error) error {
	for {
		err := op()
		if err == nil || !isRetriable(err) {
			return err
		}
		if err := w.sleepBackoff(err); err != nil {
			return err
		}
	}
}

// sleepBackoff waits for the next backoff interval. It returns cause if the retry budget is
// exhausted.
func (w *ResumableWriter) sleepBackoff(cause error) error {
	d := w.backoff.NextBackOff()
	if d == backoff.Stop {
		return cause
	}
	t := time.NewTimer(d)
	defer t.Stop()
	select {
	case <-w.ctx.Done():
		return w.ctxErr()
	case <-t.C:
		return nil
	}
}

// withRecovery calls op and, if it fails, recovers from the failure and calls op again until it
// succeeds or the failure is permanent.
func (w *ResumableWriter) withRecovery(op func() error) error {
	for {
		err := op()
		if err == nil {
			return nil
		}
		if err := w.recoverFrom(err); err != nil {
			return err
		}
	}
}

// recoverFrom closes the current stream after it failed with cause and asks the server for the
// persisted size, so that the upload can continue from there on a new stream. It returns an error
// if the upload cannot continue.
func (w *ResumableWriter) recoverFrom(cause error) error {
	w.closeStream()
	if w.ctx.Err() != nil {
		return w.ctxErr()
	}
	switch status.Code(cause) {
	case codes.NotFound:
		return status.Errorf(codes.DataLoss, "upload session %q was lost; restart the upload: %v", w.uploadID, cause)
	case codes.AlreadyExists:
		// The upload was finalized; query without backoff to retrieve the object ID.
	default:
		if !isRetriable(cause) {
			return cause
		}
		if err := w.sleepBackoff(cause); err != nil {
			return err
		}
	}

	// While the server holds the lease of the failed stream, QueryWriteStatus returns Aborted.
	resp, err := w.queryWriteStatus()
	if err != nil {
		if status.Code(err) == codes.NotFound {
			return status.Errorf(codes.DataLoss, "upload session %q was lost; restart the upload: %v", w.uploadID, err)
		}
		return err
	}
	if id := resp.GetObjectId(); id != "" {
		if !w.finishing {
			return status.Errorf(codes.FailedPrecondition, "upload session %q was finalized as %q before all bytes were written", w.uploadID, id)
		}
		if p := resp.GetPersistedSize(); p != w.written {
			return status.Errorf(codes.DataLoss, "upload session %q was finalized with %d bytes, want %d", w.uploadID, p, w.written)
		}
		w.objectID = id
		return nil
	}
	return w.resetTo(resp.GetPersistedSize())
}

func (w *ResumableWriter) openStream() error {
	ctx, cancel := context.WithCancel(w.ctx)
	stream, err := w.casClient.WriteObject(ctx)
	if err != nil {
		cancel()
		return err
	}
	s := &writeObjectStream{
		stream:   stream,
		cancel:   cancel,
		openedAt: time.Now(),
		acks:     make(chan struct{}, 1),
		done:     make(chan struct{}),
	}
	s.persisted.Store(w.bufStart)
	go s.receive()
	w.stream = s
	return w.send(&casgrpcpb.WriteObjectRequest{
		UploadId:    w.uploadID,
		WriteOffset: proto.Int64(w.bufStart),
	})
}

// closeStream cancels the current stream, if any, and waits for its receiving goroutine to exit.
func (w *ResumableWriter) closeStream() {
	if w.stream == nil {
		return
	}
	w.stream.cancel()
	<-w.stream.done
	w.stream = nil
}

// send sends req on the current stream.
func (w *ResumableWriter) send(req *casgrpcpb.WriteObjectRequest) error {
	s := w.stream
	err := s.stream.Send(req)
	if err == nil {
		return nil
	}
	if !errors.Is(err, io.EOF) {
		return err
	}
	// The stream was terminated. Its status is returned by Recv.
	select {
	case <-s.done:
	case <-w.ctx.Done():
		return w.ctxErr()
	}
	if s.err != nil {
		return s.err
	}
	return status.Error(codes.Internal, "WriteObject stream ended unexpectedly")
}

// halfClose closes the sending side of the current stream and waits until the server ends it.
func (w *ResumableWriter) halfClose() error {
	_, span := trace.StartSpan(w.ctx, "clienthelpers.ResumableWriter.halfClose")
	defer span.End()

	s := w.stream
	_ = s.stream.CloseSend()
	select {
	case <-s.done:
	case <-w.ctx.Done():
		return w.ctxErr()
	}
	return s.err
}

// rotateStream replaces the current stream with a new one before a proxy times it out.
func (w *ResumableWriter) rotateStream() error {
	if err := w.halfClose(); err != nil {
		return err
	}
	// After a half-close, the server persists all received bytes and returns the persisted size.
	p := w.stream.persisted.Load()
	w.closeStream()
	if p > w.sent {
		return status.Errorf(codes.DataLoss, "server persisted %d bytes, but only %d bytes were sent", p, w.sent)
	}
	return w.resetTo(p)
}

// waitForAck blocks until the server acknowledges bytes on the current stream or the stream ends.
func (w *ResumableWriter) waitForAck() error {
	_, span := trace.StartSpan(w.ctx, "clienthelpers.ResumableWriter.waitForAck")
	defer span.End()

	s := w.stream
	select {
	case <-s.acks:
		return nil
	case <-s.done:
		if s.persisted.Load() > w.bufStart {
			return nil
		}
		if s.err != nil {
			return s.err
		}
		return status.Error(codes.Internal, "WriteObject stream ended unexpectedly")
	case <-w.ctx.Done():
		return w.ctxErr()
	}
}

// awaitFinalResponse waits for the object ID after finish_write was sent.
func (w *ResumableWriter) awaitFinalResponse() error {
	if err := w.halfClose(); err != nil {
		return err
	}
	s := w.stream
	if s.objectID == "" {
		return status.Error(codes.Internal, "WriteObject stream ended without an object ID")
	}
	if p := s.persisted.Load(); p != w.written {
		return status.Errorf(codes.DataLoss, "server persisted %d bytes, want %d", p, w.written)
	}
	w.objectID = s.objectID
	return nil
}

// trySendPending sends all sealed chunks that were not sent on the current stream yet, opening a
// new stream if needed. If finish is true, it finalizes the upload.
func (w *ResumableWriter) trySendPending(finish bool) error {
	if w.finalized() {
		return nil
	}
	if err := w.consumeAcks(); err != nil {
		return err
	}
	if s := w.stream; s != nil && time.Since(s.openedAt) >= w.opts.maxStreamDuration {
		if err := w.rotateStream(); err != nil {
			return err
		}
	}
	hasSealed := w.sendIdx < len(w.chunks) && w.chunks[w.sendIdx].sealed
	if !hasSealed && !finish {
		return nil
	}
	if w.stream == nil {
		if err := w.openStream(); err != nil {
			return err
		}
	}

	for w.sendIdx < len(w.chunks) && w.chunks[w.sendIdx].sealed {
		chunk := w.chunks[w.sendIdx]
		last := finish && w.sendIdx == len(w.chunks)-1
		sentSinceLastFlush := chunk.end() - w.lastFlush
		req := &casgrpcpb.WriteObjectRequest{
			ChecksummedData: &casgrpcpb.ChecksummedData{
				Content: chunk.data,
				Crc32C:  proto.Uint32(crc32.Checksum(chunk.data, crc32Castagnoli)),
			},
			FinishWrite: last,
			Flush:       !last && sentSinceLastFlush >= w.flushInterval,
		}
		if err := w.send(req); err != nil {
			return err
		}
		if req.GetFlush() {
			w.lastFlush = chunk.end()
		}
		w.sent = chunk.end()
		w.sendIdx++
		if last {
			return w.awaitFinalResponse()
		}
	}

	if !finish {
		return nil
	}
	// All bytes were sent before; finalize with an empty request.
	if err := w.send(&casgrpcpb.WriteObjectRequest{FinishWrite: true}); err != nil {
		return err
	}
	return w.awaitFinalResponse()
}

// createUploader uploads an object with Create. It is used if the server doesn't implement the
// resumable upload API.
type createUploader struct {
	casClient casgrpcpb.ContentAddressableStorageServiceClient
	chunkSize int
	stream    casgrpcpb.ContentAddressableStorageService_CreateClient
	cancel    context.CancelFunc
	buf       []byte
}

func (u *createUploader) write(ctx context.Context, p []byte) (int, error) {
	var n int
	for len(p) > 0 {
		if u.buf == nil {
			u.buf = make([]byte, 0, u.chunkSize)
		}
		k := min(len(p), u.chunkSize-len(u.buf))
		u.buf = append(u.buf, p[:k]...)
		p = p[k:]
		n += k
		if len(u.buf) == u.chunkSize {
			if err := u.flush(ctx); err != nil {
				return n, err
			}
		}
	}
	return n, nil
}

// flush sends the buffered bytes.
func (u *createUploader) flush(ctx context.Context) error {
	if u.stream == nil {
		streamCtx, cancel := context.WithCancel(ctx)
		stream, err := u.casClient.Create(streamCtx)
		if err != nil {
			cancel()
			return err
		}
		u.stream = stream
		u.cancel = cancel
	}
	if len(u.buf) == 0 {
		return nil
	}
	req := &casgrpcpb.CreateRequest{
		ChecksummedData: &casgrpcpb.ChecksummedData{
			Content: u.buf,
			Crc32C:  proto.Uint32(crc32.Checksum(u.buf, crc32Castagnoli)),
		},
	}
	// Create is non-resumable (any Send error is fatal, so bytes are never retained for retries),
	// and grpc-go may still read the request after Send returns, so drop u.buf instead of reusing it.
	u.buf = nil
	if err := u.stream.Send(req); err != nil {
		if !errors.Is(err, io.EOF) {
			return err
		}
		// The stream was terminated. Its status is returned by CloseAndRecv.
		if _, err := u.stream.CloseAndRecv(); err != nil {
			return err
		}
		return status.Error(codes.Internal, "Create stream ended unexpectedly")
	}
	return nil
}

func (u *createUploader) close(ctx context.Context) (string, error) {
	if err := u.flush(ctx); err != nil {
		return "", err
	}
	resp, err := u.stream.CloseAndRecv()
	if err != nil {
		return "", err
	}
	id := resp.GetObjectId()
	if id == "" {
		return "", status.Error(codes.Internal, "Create stream ended without an object ID")
	}
	return id, nil
}

func (u *createUploader) abort() {
	if u.cancel != nil {
		u.cancel()
		u.cancel = nil
	}
	u.stream = nil
	u.buf = nil
}
