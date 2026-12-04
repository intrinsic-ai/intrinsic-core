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

package transfer

import (
	"context"
	"fmt"
	"io"
	"log/slog"
	"time"

	"intrinsic/storage/content_addressable_storage/pkg/clienthelpers"
	"intrinsic/storage/content_addressable_storage/pkg/idhandling"
	caspb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
)

const (
	// defaultUploadRetryInitialBackoff and defaultUploadRetryMaxBackoff match
	// ResumableWriter's lease-aware defaults for cloud CAS (which holds a failed
	// stream's upload lease for up to 15 seconds).
	defaultUploadRetryInitialBackoff = 500 * time.Millisecond
	defaultUploadRetryMaxBackoff     = 5 * time.Second

	// maxDataLossRestarts bounds how many times uploadImpl restarts from byte 0
	// if upstream CAS returns codes.DataLoss (for example, if the server lost
	// the upload session after bytes were discarded from ResumableWriter's buffer).
	maxDataLossRestarts = 1
)

// UploadResult represents the outcome of a successful upload operation.
type UploadResult struct {
	// Digest is the CAS digest (SHA-512) of the uploaded object.
	Digest string
	// Size is the size of the uploaded object in bytes.
	Size uint64
	// Err is set if the async operation failed.
	Err error
}

// UploaderOption configures an Uploader.
type UploaderOption func(*Uploader)

// WithResumableUpload configures whether the uploader uses the resumable upload
// API (clienthelpers.GetResumableWriter) instead of legacy unary-stream Create.
func WithResumableUpload(enabled bool) UploaderOption {
	return func(u *Uploader) {
		u.resumableUpload = enabled
	}
}

// WithUploadBufferSize configures the in-memory buffer size in bytes for resumable
// upstream uploads. Callers must pass a size >= MinUploadBufferSize; smaller values
// cause clienthelpers.GetResumableWriter to fail with codes.InvalidArgument.
func WithUploadBufferSize(size int) UploaderOption {
	return func(u *Uploader) {
		u.bufferSize = size
	}
}

// withUploadRetryBackoff overrides the retry backoff used by ResumableWriter (for tests).
func withUploadRetryBackoff(initial, max time.Duration) UploaderOption {
	return func(u *Uploader) {
		u.retryInitialBackoff = initial
		u.retryMaxBackoff = max
	}
}

// Uploader manages the concurrent uploading of local objects to an upstream CAS service.
type Uploader struct {
	upstreamClient      caspb.ContentAddressableStorageServiceClient
	localClient         caspb.ContentAddressableStorageServiceClient
	dualStatter         *dualStatter
	timeout             Timeout
	resumableUpload     bool
	bufferSize          int
	retryInitialBackoff time.Duration
	retryMaxBackoff     time.Duration
}

// NewUploader creates a new uploader using the provided CAS clients.
func NewUploader(
	upstreamClient caspb.ContentAddressableStorageServiceClient,
	localClient caspb.ContentAddressableStorageServiceClient,
	dualStatter *dualStatter,
	cfg Timeout,
	opts ...UploaderOption,
) *Uploader {
	if cfg.MinSpeedBps == 0 {
		cfg.MinSpeedBps = 1
	}
	u := &Uploader{
		upstreamClient:      upstreamClient,
		localClient:         localClient,
		dualStatter:         dualStatter,
		timeout:             cfg,
		bufferSize:          DefaultUploadBufferSize,
		retryInitialBackoff: defaultUploadRetryInitialBackoff,
		retryMaxBackoff:     defaultUploadRetryMaxBackoff,
	}
	for _, opt := range opts {
		opt(u)
	}
	return u
}

// Upload pushes the local object associated with the given digest to the upstream CAS service.
// It skips the upload if the object already exists upstream.
func (u *Uploader) Upload(ctx context.Context, digest string) (*UploadResult, error) {
	objectID, err := idhandling.AddSchema(digest) // performs also validation
	if err != nil {
		return nil, fmt.Errorf("invalid digest: %w", err)
	}

	// Determine size and upstream/local status of the object.
	statRes, err := u.dualStatter.stat(ctx, digest)
	if err != nil {
		return nil, fmt.Errorf("stat failed: %w", err)
	}

	if statRes.Upstream {
		return &UploadResult{Digest: digest, Size: statRes.Size}, nil
	}

	if !statRes.Locally {
		return nil, status.Errorf(codes.NotFound, "object %q not found locally for upload", digest)
	}

	recordAttempt(ctx, OpUpload)

	trackActiveOperations(ctx, OpUpload, 1)
	defer trackActiveOperations(ctx, OpUpload, -1)

	start := time.Now()

	read, err := u.uploadImpl(ctx, objectID, statRes.Size)
	duration := time.Since(start)
	if err != nil {
		recordFailed(ctx, OpUpload)
		slog.Error("Upload failed", slog.String("digest", digest), slog.Int64("duration_millis", duration.Milliseconds()), slog.Uint64("bytes_transferred", read), slog.Any("error", err))
		return nil, err
	}

	recordTransferredBytes(ctx, OpUpload, int64(read))
	recordCompleted(ctx, OpUpload)
	slog.Info("Upload succeeded", slog.String("digest", digest), slog.Int64("duration_millis", duration.Milliseconds()), slog.Uint64("bytes_transferred", read))
	if u.dualStatter != nil {
		u.dualStatter.RecordUpload(digest, read)
	}
	return &UploadResult{Digest: digest, Size: read}, nil
}

func (u *Uploader) uploadImpl(ctx context.Context, objectID string, size uint64) (uint64, error) {
	if u.resumableUpload {
		return u.uploadResumable(ctx, objectID, size)
	}
	return u.uploadLegacy(ctx, objectID, size)
}

func (u *Uploader) uploadLegacy(ctx context.Context, objectID string, size uint64) (uint64, error) {
	timeout := u.timeout.Effective(size)

	runCtx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()

	getStream, err := u.localClient.Get(runCtx, &caspb.GetRequest{ObjectId: objectID})
	if err != nil {
		return 0, fmt.Errorf("local get failed: %w", err)
	}

	createStream, err := u.upstreamClient.Create(runCtx)
	if err != nil {
		return 0, fmt.Errorf("upstream create failed: %w", err)
	}

	var read uint64
	for {
		res, err := getStream.Recv()
		if err == io.EOF {
			break
		}
		if err != nil {
			recordWastedBytes(ctx, OpUpload, int64(read))
			return read, fmt.Errorf("local recv failed: %w", err)
		}

		err = createStream.Send(&caspb.CreateRequest{
			ChecksummedData: res.ChecksummedData,
		})
		if err != nil {
			recordWastedBytes(ctx, OpUpload, int64(read))
			return read, fmt.Errorf("upstream send failed: %w", err)
		}
		read += uint64(len(res.ChecksummedData.GetContent()))
	}

	uploadedResponse, err := createStream.CloseAndRecv()
	if err != nil {
		return read, fmt.Errorf("upstream close and recv failed: %w", err)
	}
	if uploadedResponse.GetObjectId() != objectID {
		recordWastedBytes(ctx, OpUpload, int64(read))
		return read, fmt.Errorf("hash mismatch: got %q, want %q", uploadedResponse.GetObjectId(), objectID)
	}

	return read, nil
}

func (u *Uploader) uploadResumable(ctx context.Context, objectID string, size uint64) (uint64, error) {
	timeout := u.timeout.Effective(size)

	runCtx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()

	for attempt := 0; ; attempt++ {
		read, err, fromUpstream := u.uploadAttempt(runCtx, objectID, size)
		if err == nil {
			return read, nil
		}
		if read > 0 {
			recordWastedBytes(ctx, OpUpload, int64(read))
		}
		if fromUpstream && status.Code(err) == codes.DataLoss && attempt < maxDataLossRestarts && runCtx.Err() == nil {
			slog.Warn("Upstream upload session lost (DataLoss), restarting from byte 0",
				slog.String("object_id", objectID),
				slog.Uint64("bytes_read", read),
				slog.Any("error", err))
			continue
		}
		return read, err
	}
}

// uploadAttempt streams objectID from local CAS to upstream CAS using a single ResumableWriter.
// It returns the number of bytes written to the writer, any error, and whether the error came
// from the upstream writer (as opposed to reading from local CAS or verifying the final hash).
func (u *Uploader) uploadAttempt(runCtx context.Context, objectID string, size uint64) (uint64, error, bool) {
	attemptCtx, attemptCancel := context.WithCancel(runCtx)

	w, err := clienthelpers.GetResumableWriter(
		attemptCtx,
		clienthelpers.WithCASClient(u.upstreamClient),
		clienthelpers.WithBufferSize(u.bufferSize),
		clienthelpers.WithExpectedObjectSize(int64(size)),
		clienthelpers.WithInfiniteRetries(),
		clienthelpers.WithRetryBackoff(u.retryInitialBackoff, u.retryMaxBackoff),
	)
	if err != nil {
		attemptCancel()
		return 0, fmt.Errorf("upstream resumable write failed: %w", err), true
	}
	// Cancel attemptCtx before closing w so that on any error/abort path, Close sees a
	// cancelled context and does not finalize a truncated upload. On the happy path, w.Close()
	// is called explicitly below while attemptCtx is still active, making this deferred Close a
	// no-op.
	defer func() {
		attemptCancel()
		_ = w.Close()
	}()

	getStream, err := u.localClient.Get(attemptCtx, &caspb.GetRequest{ObjectId: objectID})
	if err != nil {
		return 0, fmt.Errorf("local get failed: %w", err), false
	}

	checksummer := clienthelpers.NewChecksummer()
	var read uint64
	for {
		res, err := getStream.Recv()
		if err == io.EOF {
			break
		}
		if err != nil {
			return read, fmt.Errorf("local recv failed: %w", err), false
		}

		cd := res.GetChecksummedData()
		content := cd.GetContent()
		if cd != nil && cd.Crc32C != nil {
			checksummer.Reset()
			_, _ = checksummer.Write(content)
			if gotCRC := checksummer.Sum32(); gotCRC != *cd.Crc32C {
				return read, status.Errorf(codes.DataLoss, "local read checksum mismatch: computed 0x%08x, expected 0x%08x", gotCRC, *cd.Crc32C), false
			}
		}

		if len(content) == 0 {
			continue
		}

		n, err := w.Write(content)
		read += uint64(n)
		if err != nil {
			return read, fmt.Errorf("upstream write failed: %w", err), true
		}
		if n != len(content) {
			return read, fmt.Errorf("upstream short write: wrote %d of %d bytes: %w", n, len(content), io.ErrShortWrite), true
		}
	}

	if err := w.Close(); err != nil {
		return read, fmt.Errorf("upstream close failed: %w", err), true
	}
	if w.ObjectID() != objectID {
		return read, fmt.Errorf("hash mismatch: got %q, want %q", w.ObjectID(), objectID), false
	}

	return read, nil, false
}
