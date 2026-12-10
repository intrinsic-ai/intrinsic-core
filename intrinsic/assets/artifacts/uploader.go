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

// Package uploader provides a stateful uploader for Asset-related artifacts.
package uploader

import (
	"context"
	"crypto/sha512"
	"fmt"
	"hash"
	"slices"
	"strings"
	"sync"
	"time"

	"intrinsic/storage/content_addressable_storage/pkg/clienthelpers"

	log "github.com/golang/glog"
	"github.com/pborman/uuid"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	rdpb "intrinsic/assets/data/proto/v1/referenced_data_go_proto"
	caspb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"
)

const (
	// casUploadChunkSize is the maximum byte size of each chunk sent on the legacy CAS Create
	// stream.
	//
	// While the AssetArtifacts server configures a large gRPC max receive message size for
	// UploadChunk requests, the backend CAS gRPC server uses the default 4 MiB limit.
	casUploadChunkSize = clienthelpers.DefaultUploadChunkSize
	// defaultCASBufferSize is the default buffer size of the resumable CAS writer; see
	// WithResumableUpload.
	defaultCASBufferSize              = 64 * 1024 * 1024
	defaultIdleTimeout                = 30 * time.Second
	defaultMaxConcurrentActiveUploads = 100
	defaultFinalizedRetentionTimeout  = 5 * time.Minute
	defaultMaxSendDuration            = 5 * time.Minute
	defaultMaxFinalizeDuration        = 5 * time.Minute
)

// UploaderOption is a functional option for configuring an Uploader.
type UploaderOption func(*Uploader)

// WithIdleTimeout sets the inactivity timeout for uploads created by the Uploader.
//
// The idle timer is paused while a call to Send or Finalize of an upload runs, so that an upload
// is not aborted while it waits for CAS. Such calls are bounded by WithMaxSendDuration and
// WithMaxFinalizeDuration instead. Defaults to 30 seconds.
//
// A non-positive duration disables the idle timeout. This is not recommended: the uploads of
// clients that go away then hold their concurrency slot (and, with WithResumableUpload, their CAS
// buffer) until they are aborted.
func WithIdleTimeout(d time.Duration) UploaderOption {
	return func(u *Uploader) {
		u.idleTimeout = d
	}
}

func WithMaxSendDuration(d time.Duration) UploaderOption {
	return func(u *Uploader) {
		u.maxSendDuration = d
	}
}

func WithMaxFinalizeDuration(d time.Duration) UploaderOption {
	return func(u *Uploader) {
		u.maxFinalizeDuration = d
	}
}

// WithRetentionTimeout sets the retention timeout for finalized uploads in the Uploader.
func WithRetentionTimeout(d time.Duration) UploaderOption {
	return func(u *Uploader) {
		u.retentionTimeout = d
	}
}

// WithMaxConcurrentUploads sets the maximum number of concurrent active uploads.
func WithMaxConcurrentUploads(limit int) UploaderOption {
	return func(u *Uploader) {
		u.maxConcurrentUploads = limit
	}
}

// WithResumableUpload configures the Uploader to use the CAS resumable upload API
// ([clienthelpers.GetResumableWriter]) instead of the legacy Create streaming RPC.
//
// Each upload keeps up to defaultCASBufferSize (64 MiB) of unacknowledged data in memory so it can
// recover from transient CAS failures without restarting; with WithMaxConcurrentUploads(n), uploads
// can hold up to n*64 MiB in total.
func WithResumableUpload() UploaderOption {
	return withResumableUpload(defaultCASBufferSize)
}

func withResumableUpload(bufferSize int) UploaderOption {
	return func(u *Uploader) {
		u.newCASWriter = func(uploadCtx context.Context) (casWriter, error) {
			rw, err := clienthelpers.GetResumableWriter(uploadCtx,
				clienthelpers.WithCASClient(u.casClient),
				clienthelpers.WithBufferSize(bufferSize),
			)
			if err != nil {
				return nil, err
			}
			return &resumableCASWriter{writer: rw}, nil
		}
	}
}

// New creates a new Uploader.
func New(client caspb.ContentAddressableStorageServiceClient, opts ...UploaderOption) *Uploader {
	u := &Uploader{
		casClient:            client,
		idleTimeout:          defaultIdleTimeout,
		maxConcurrentUploads: defaultMaxConcurrentActiveUploads,
		maxFinalizeDuration:  defaultMaxFinalizeDuration,
		maxSendDuration:      defaultMaxSendDuration,
		newCASWriter:         newCreateStreamCASWriter(client),
		retentionTimeout:     defaultFinalizedRetentionTimeout,
		uploads:              make(map[string]Upload),
	}
	for _, opt := range opts {
		opt(u)
	}

	return u
}

// Uploader manages a bounded collection of stateful uploads with active limits and retention cleanup.
type Uploader struct {
	activeCount          int
	casClient            caspb.ContentAddressableStorageServiceClient
	idleTimeout          time.Duration
	maxConcurrentUploads int
	maxFinalizeDuration  time.Duration
	maxSendDuration      time.Duration
	mu                   sync.Mutex // Protects access to the uploads map and activeCount.
	newCASWriter         func(ctx context.Context) (casWriter, error)
	retentionTimeout     time.Duration
	uploads              map[string]Upload
}

// Add checks limits, starts a new upload, registers it, and returns the new upload's ID and whether
// the artifact already exists in CAS.
//
// If the artifact already exists in CAS, a no-op Upload is returned.
func (u *Uploader) Add(ctx context.Context, digest string) (string, bool, error) {
	u.mu.Lock()
	if u.activeCount >= u.maxConcurrentUploads {
		u.mu.Unlock()
		log.WarningContextf(ctx, "Max concurrent active uploads limit (%d) reached", u.maxConcurrentUploads)
		return "", false, status.Error(codes.ResourceExhausted, "too many concurrent active uploads, try again later")
	}
	u.activeCount++
	u.mu.Unlock()

	id := uuid.New()
	upload, artifactExists, err := u.newUpload(ctx, id, digest)
	if err != nil {
		u.mu.Lock()
		u.activeCount--
		u.mu.Unlock()
		if ctx.Err() != nil {
			log.WarningContextf(ctx, "Uploader.Add cancelled by caller: %v", err)
		} else {
			log.ErrorContextf(ctx, "Failed to start new upload in Uploader.Add: %v", err)
		}
		return "", false, err
	}

	u.mu.Lock()
	u.uploads[id] = upload
	u.mu.Unlock()

	upload.startIdleTimer()

	return id, artifactExists, nil
}

// Get retrieves an upload by ID.
func (u *Uploader) Get(id string) (Upload, error) {
	u.mu.Lock()
	defer u.mu.Unlock()

	upload, ok := u.uploads[id]
	if !ok {
		log.Warningf("Upload session %q not found in active uploads map", id)
		return nil, status.Errorf(codes.NotFound, "upload %q not found", id)
	}

	return upload, nil
}

func (u *Uploader) newUpload(
	ctx context.Context, id, digest string,
) (upload Upload, artifactExists bool, err error) {
	if digest != "" {
		algo, hash, err := parseDigest(digest)
		if err != nil {
			return nil, false, err
		}
		// CAS is content-addressed by SHA-512, so non-sha512 digests (e.g., highwayhash128 on raw GZF
		// ReferencedData protos) cannot be looked up in CAS and fall back to a streaming upload.
		if algo == "sha512" {
			// Check whether the associated object exists in CAS.
			casURI := "intcas://" + hash
			_, err := u.casClient.Stat(ctx, &caspb.StatRequest{ObjectId: casURI})
			switch status.Code(err) {
			case codes.OK:
				return u.newNoOpUpload(id, casURI, digest), true, nil
			case codes.NotFound:
				// Artifact does not exist in CAS; proceed with streaming upload.
			default:
				if ctx.Err() != nil {
					return nil, false, status.FromContextError(ctx.Err()).Err()
				}
				return nil, false, status.Errorf(startUploadErrorCode(err), "failed to stat CAS object for digest %q: %v", digest, err)
			}
		}
	}

	upload, err = u.newCASUpload(ctx, id)
	if err != nil {
		return nil, false, err
	}

	return upload, false, nil
}

func (u *Uploader) newNoOpUpload(id, casURI, digest string) Upload {
	return &noOpUpload{
		casURI: casURI,
		digest: digest,
		state:  u.newUploadState(id, nil),
	}
}

func (u *Uploader) newCASUpload(ctx context.Context, id string) (Upload, error) {
	// The writer uses uploadCtx for the whole upload, which spans later UploadChunk and
	// FinalizeUpload requests. Therefore, uploadCtx must not be cancelled when ctx (the request
	// that starts the upload) ends; it is cancelled by release when the upload is finalized or
	// aborted.
	uploadCtx, cancel := context.WithCancel(context.WithoutCancel(ctx))

	// Starting the writer calls CAS. Only until it returns, cancel
	// uploadCtx if the caller goes away; stop() removes this link.
	stop := context.AfterFunc(ctx, cancel)
	w, err := u.newCASWriter(uploadCtx)
	if !stop() && err == nil {
		// ctx was cancelled after the writer was started. Make sure that uploadCtx is cancelled
		// before discarding, so that discard doesn't finalize an empty object.
		cancel()
		w.discard()
		err = context.Cause(ctx)
	}
	if err != nil {
		cancel()
		if ctx.Err() != nil {
			log.WarningContextf(ctx, "CAS upload startup cancelled by caller: %v", err)
			return nil, status.FromContextError(ctx.Err()).Err()
		}
		log.ErrorContextf(ctx, "Failed to start CAS upload: %v", err)
		return nil, status.Errorf(startUploadErrorCode(err), "failed to create CAS stream: %v", err)
	}

	upload := &casUpload{
		writer:         w,
		checksummer:    clienthelpers.NewChecksummer(),
		shaChecksummer: sha512.New(),
	}
	upload.state = u.newUploadState(id, func() {
		// Cancelling makes a blocked write or finalize return quickly. The writer is not safe for
		// concurrent use, so it is discarded once the current Send or Finalize, if any, returns.
		cancel()
		go upload.discardWriter()
	})
	return upload, nil
}

// TODO(b/592159894): remove the legacy Create fallback once all servers implement the resumable
// upload protocol.
func newCreateStreamCASWriter(casClient caspb.ContentAddressableStorageServiceClient) func(context.Context) (casWriter, error) {
	return func(uploadCtx context.Context) (casWriter, error) {
		casStream, err := casClient.Create(uploadCtx)
		if err != nil {
			return nil, err
		}
		return &createStreamCASWriter{
			stream:      casStream,
			checksummer: clienthelpers.NewChecksummer(),
		}, nil
	}
}

// newUploadState returns the state of a new upload. The caller must call startIdleTimer once the
// upload is registered in Uploader.uploads. release is called once when the upload is finalized or
// aborted, with the state lock held; it must not block.
func (u *Uploader) newUploadState(id string, release func()) *uploadState {
	return &uploadState{
		id:                  id,
		idleTimeout:         u.idleTimeout,
		maxFinalizeDuration: u.maxFinalizeDuration,
		maxSendDuration:     u.maxSendDuration,
		onFinalized:         func() { u.finalizeUpload(id) },
		release:             release,
	}
}

func (u *Uploader) finalizeUpload(id string) {
	u.mu.Lock()
	u.activeCount--
	u.mu.Unlock()

	time.AfterFunc(u.retentionTimeout, func() {
		u.mu.Lock()
		defer u.mu.Unlock()

		log.V(1).Infof("Retention expired; removing finalized upload session %q", id)
		delete(u.uploads, id)
	})
}

// Upload represents an active upload session.
type Upload interface {
	// Abort cancels the upload and cleans up all resources.
	//
	// If the upload has already been finalized, then this is a no-op.
	Abort()
	// Finalize closes the upload, verifies the digest, and returns the ReferencedData.
	//
	// If the upload has already been finalized, it returns the cached result.
	Finalize(ctx context.Context, expectedDigest string) (*rdpb.ReferencedData, error)
	// Send uploads a chunk of data.
	//
	// Enforces sequential offsets.
	Send(ctx context.Context, offset int64, data []byte) error
	// startIdleTimer starts the upload's idle timer. Called by Uploader.Add once the upload is
	// registered in Uploader.uploads.
	startIdleTimer()
}

// noOpUpload represents an active upload session for an artifact that already exists in CAS.
type noOpUpload struct {
	casURI string
	digest string
	state  *uploadState
}

// Send is a no-op that refreshes the upload session's inactivity timer.
func (u *noOpUpload) Send(ctx context.Context, offset int64, data []byte) error {
	return u.state.touch()
}

// Finalize verifies the expected digest against the existing digest and returns the ReferencedData.
//
// If the upload has already been finalized, it returns the cached result.
func (u *noOpUpload) Finalize(ctx context.Context, expectedDigest string) (*rdpb.ReferencedData, error) {
	return u.state.finalize(ctx, u.casURI, u.digest, expectedDigest)
}

// Abort cancels the upload and cleans up all resources.
func (u *noOpUpload) Abort() {
	u.state.abort()
}

func (u *noOpUpload) startIdleTimer() {
	u.state.startIdleTimer()
}

// casWriter writes a single object's bytes to CAS and returns its object ID on finalize.
// Implementations are not safe for concurrent use; casUpload serializes calls with sendMu.
type casWriter interface {
	write(data []byte) error
	finalize() (string, error)
	// discard releases resources after the upload's context has been cancelled, without finalizing.
	discard()
	// errorCode returns the gRPC status code to report to the client for a permanent writer error.
	errorCode(err error) codes.Code
}

// resumableCASWriter uploads an object using [clienthelpers.ResumableWriter], which recovers from
// transient CAS failures internally.
type resumableCASWriter struct {
	writer *clienthelpers.ResumableWriter
}

func (w *resumableCASWriter) write(data []byte) error {
	_, err := w.writer.Write(data)
	return err
}

func (w *resumableCASWriter) finalize() (string, error) {
	err := w.writer.Close()
	return w.writer.ObjectID(), err
}

func (w *resumableCASWriter) discard() {
	_ = w.writer.Close()
}

func (w *resumableCASWriter) errorCode(err error) codes.Code {
	return writerErrorCode(err)
}

// createStreamCASWriter uploads an object using the legacy CAS Create client-streaming RPC.
type createStreamCASWriter struct {
	stream      caspb.ContentAddressableStorageService_CreateClient
	checksummer hash.Hash32
}

func (w *createStreamCASWriter) write(data []byte) error {
	// Split the incoming chunk into casUploadChunkSize sub-chunks to decouple AssetArtifacts'
	// maximum request size from that of the CAS server.
	for subChunk := range slices.Chunk(data, casUploadChunkSize) {
		w.checksummer.Reset()
		w.checksummer.Write(subChunk)
		if err := w.stream.Send(&caspb.CreateRequest{
			ChecksummedData: &caspb.ChecksummedData{
				Content: subChunk,
				Crc32C:  proto.Uint32(w.checksummer.Sum32()),
			},
		}); err != nil {
			return err
		}
	}
	return nil
}

func (w *createStreamCASWriter) finalize() (string, error) {
	resp, err := w.stream.CloseAndRecv()
	if err != nil {
		return "", err
	}
	return resp.GetObjectId(), nil
}

func (w *createStreamCASWriter) discard() {
	// The stream's context has already been cancelled, which terminates the gRPC Create stream.
}

func (w *createStreamCASWriter) errorCode(error) codes.Code {
	return codes.Internal
}

// casUpload represents an active upload session that streams chunks to CAS.
type casUpload struct {
	state *uploadState

	// sendMu serializes Send, Finalize and discarding the writer, because the writer is not safe
	// for concurrent use. Only cancelling the writer's context (see newCASUpload) is done without
	// it.
	sendMu sync.Mutex
	// writer is nil once it is finalized or discarded. Dropping it releases its buffer while the
	// finalized upload stays registered for the retention timeout. Guarded by sendMu.
	writer casWriter

	// Stream position & retry deduplication
	expectedOffset    int64
	lastChunkMetadata *chunkMetadata

	// Checksumming
	checksummer    hash.Hash32
	shaChecksummer hash.Hash
}

// Send uploads a chunk of data.
//
// Enforces sequential offsets.
func (u *casUpload) Send(ctx context.Context, offset int64, data []byte) error {
	u.sendMu.Lock()
	defer u.sendMu.Unlock()

	// The idle timer is paused while Send runs, because write may block while CAS persists data
	// or while the writer recovers from a failure. Send is bounded by maxSendDuration instead.
	if finalized, _, err := u.state.beginOp("Send", u.state.maxSendDuration); finalized {
		err = finalizedErr(err)
		log.WarningContextf(ctx, "Upload Send rejected: session already finalized/inactive: %v", err)
		return err
	}
	defer u.state.endOp()

	chunkMetadata := u.newChunkMetadata(offset, data)

	if offset != u.expectedOffset {
		if chunkMetadata.Equal(u.lastChunkMetadata) {
			log.V(2).InfoContextf(ctx, "Ignoring duplicate chunk retry at offset %d (size %d bytes)", offset, len(data))
			return nil
		}
		log.WarningContextf(ctx, "Upload chunk offset mismatch: got offset %d, expected %d; aborting session", offset, u.expectedOffset)
		u.state.abort()
		u.discardWriterLocked()
		return status.Errorf(codes.InvalidArgument, "offset mismatch: got %d, expected %d", offset, u.expectedOffset)
	}

	// The writer splits the data into requests that fit the CAS server's maximum message size and
	// checksums them. Offset tracking, retry deduplication, and SHA-512 hashing still operate on the
	// full UploadChunk payload.
	if err := u.writer.write(data); err != nil {
		code := u.writer.errorCode(err)
		aborted, abortErr := u.state.abort()
		u.discardWriterLocked()
		if !aborted {
			// The upload was aborted or finalized while write was blocked (e.g., by Abort).
			log.WarningContextf(ctx, "Upload Send interrupted at offset %d: %v (writer error: %v)", offset, abortErr, err)
			return abortErr
		}
		log.ErrorContextf(ctx, "Failed to send chunk (offset %d, size %d) to CAS: %v; aborting session", offset, len(data), err)
		return status.Errorf(code, "failed to send chunk to CAS: %v", err)
	}

	u.shaChecksummer.Write(data)
	u.lastChunkMetadata = chunkMetadata
	u.expectedOffset += int64(len(data))

	return nil
}

// Finalize closes the upload, verifies the digest, and returns the ReferencedData.
//
// If the upload has already been finalized, it returns the cached result.
func (u *casUpload) Finalize(ctx context.Context, expectedDigest string) (*rdpb.ReferencedData, error) {
	u.sendMu.Lock()
	defer u.sendMu.Unlock()

	if finalized, ref, err := u.state.beginOp("Finalize", u.state.maxFinalizeDuration); finalized {
		log.InfoContextf(ctx, "Upload Finalize called on already finalized session; returning cached result (err: %v)", err)
		return ref, err
	}
	defer u.state.endOp()

	objectID, errCode, err := u.finalizeWriterLocked()
	if err != nil {
		// If the upload was aborted meanwhile, this returns the cached abort error.
		ref, finalErr, transitioned := u.state.trySetFinalState(nil, status.Errorf(errCode, "failed to close CAS stream: %v", err))
		if !transitioned {
			log.WarningContextf(ctx, "Upload Finalize interrupted: %v (writer error: %v)", finalErr, err)
		} else {
			log.ErrorContextf(ctx, "Failed to close CAS stream on Finalize: %v", err)
		}
		return ref, finalErr
	}

	computedDigest := fmt.Sprintf("sha512:%x", u.shaChecksummer.Sum(nil))
	return u.state.finalize(ctx, objectID, computedDigest, expectedDigest)
}

// Abort cancels the upload and cleans up all resources.
//
// If the upload has already been finalized, then this is a no-op.
func (u *casUpload) Abort() {
	u.state.abort()
}

func (u *casUpload) startIdleTimer() {
	u.state.startIdleTimer()
}

// discardWriter discards the writer, waiting for a running Send or Finalize to return.
func (u *casUpload) discardWriter() {
	u.sendMu.Lock()
	defer u.sendMu.Unlock()
	u.discardWriterLocked()
}

// discardWriterLocked discards the writer if it has not already been finalized or discarded.
// sendMu must be held.
func (u *casUpload) discardWriterLocked() {
	if u.writer != nil {
		u.writer.discard()
		u.writer = nil
	}
}

// finalizeWriterLocked finalizes the writer and clears u.writer. sendMu must be held.
func (u *casUpload) finalizeWriterLocked() (string, codes.Code, error) {
	if u.writer == nil {
		return "", codes.Internal, status.Error(codes.Internal, "CAS writer already closed")
	}
	w := u.writer
	u.writer = nil
	objectID, err := w.finalize()
	if err != nil {
		return "", w.errorCode(err), err
	}
	return objectID, codes.OK, nil
}

func (u *casUpload) checksum(data []byte) uint32 {
	u.checksummer.Reset()
	u.checksummer.Write(data)
	return u.checksummer.Sum32()
}

func (u *casUpload) newChunkMetadata(offset int64, data []byte) *chunkMetadata {
	return &chunkMetadata{
		crc32c: u.checksum(data),
		offset: offset,
		size:   int64(len(data)),
	}
}

func writerErrorCode(err error) codes.Code {
	if status.Code(err) == codes.DataLoss || isTransientCASError(err) {
		return codes.Aborted
	}
	return codes.Internal
}

func startUploadErrorCode(err error) codes.Code {
	if isTransientCASError(err) {
		return codes.Unavailable
	}
	return codes.Internal
}

func isTransientCASError(err error) bool {
	st := status.Convert(err)
	switch st.Code() {
	case codes.Unavailable, codes.DeadlineExceeded, codes.ResourceExhausted, codes.Aborted:
		return true
	case codes.Internal:
		// Proxies send RST_STREAM(INTERNAL_ERROR) when a CAS pod dies.
		return strings.Contains(st.Message(), "RST_STREAM")
	}
	return false
}

// uploadState manages the shared lifecycle, timeout timer, and cached results of an Upload.
type uploadState struct {
	err                 error
	finalized           bool
	id                  string // ID of the upload, for logging.
	idleTimeout         time.Duration
	maxFinalizeDuration time.Duration
	maxSendDuration     time.Duration
	onFinalized         func()
	ref                 *rdpb.ReferencedData
	// release frees the resources of the upload. It is called once, when the upload is finalized
	// or aborted.
	release  func()
	stateMu  sync.Mutex  // Protects lifecycle state, timer, and cached results.
	timer    *time.Timer // Active idle or operation timer; only one is active at a time.
	timerGen uint64      // Incremented whenever timer is stopped or re-armed to ignore stale callbacks.
}

// startIdleTimer starts the upload's idle timer. Must be called once after the upload is
// registered in Uploader.uploads.
func (s *uploadState) startIdleTimer() {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()
	if !s.finalized {
		s.armIdleTimerLocked()
	}
}

// abort cancels the upload and cleans up all resources. It returns true if this call aborted the
// upload, or false and the cached error if the upload was already finalized (or aborted); then it
// is a no-op.
func (s *uploadState) abort() (bool, error) {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	if s.finalized {
		return false, finalizedErr(s.err)
	}
	_, err := s.setFinalStateLocked(nil, status.Error(codes.Aborted, "upload session aborted"))
	return true, err
}

func (s *uploadState) finalize(ctx context.Context, casURI, computedDigest, expectedDigest string) (*rdpb.ReferencedData, error) {
	if finalized, ref, err := s.getFinalState(); finalized {
		log.InfoContextf(ctx, "Upload Finalize called on already finalized session; returning cached result (err: %v)", err)
		return ref, err
	}

	if err := verifyDigest(expectedDigest, computedDigest); err != nil {
		log.WarningContextf(ctx, "Upload finalization failed: %v", err)
		return s.setFinalState(nil, err)
	}

	return s.setFinalState(&rdpb.ReferencedData{
		Data: &rdpb.ReferencedData_Reference{
			Reference: casURI,
		},
		Digest: computedDigest,
	}, nil)
}

func (s *uploadState) getFinalState() (bool, *rdpb.ReferencedData, error) {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	return s.finalized, s.ref, s.err
}

func (s *uploadState) setFinalState(ref *rdpb.ReferencedData, err error) (*rdpb.ReferencedData, error) {
	ref, err, _ = s.trySetFinalState(ref, err)
	return ref, err
}

// trySetFinalState transitions the upload to finalized if it was not already finalized, and
// returns the resulting cached state along with whether this call performed the transition.
func (s *uploadState) trySetFinalState(ref *rdpb.ReferencedData, err error) (*rdpb.ReferencedData, error, bool) {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	if s.finalized {
		return s.ref, s.err, false
	}
	ref, err = s.setFinalStateLocked(ref, err)
	return ref, err, true
}

func (s *uploadState) setFinalStateLocked(ref *rdpb.ReferencedData, err error) (*rdpb.ReferencedData, error) {
	if s.finalized {
		return s.ref, s.err
	}

	s.stopTimerLocked()

	if s.release != nil {
		s.release()
		s.release = nil
	}

	s.finalized = true
	s.ref = ref
	s.err = err

	if s.onFinalized != nil {
		s.onFinalized()
		s.onFinalized = nil
	}

	return ref, err
}

// touch resets the idle timer. It returns an error if the upload is finalized.
func (s *uploadState) touch() error {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	if s.finalized {
		return finalizedErr(s.err)
	}

	s.armIdleTimerLocked()

	return nil
}

// beginOp replaces the idle timer with a timer for the operation op until endOp is called, so that
// an upload is not aborted for inactivity while an operation that may block runs. The operation
// timer aborts the upload after maxDuration (non-positive disables it).
//
// If the upload is already finalized (or aborted), beginOp does not arm a timer and returns
// finalized=true along with the cached result; otherwise it returns false, nil, nil.
func (s *uploadState) beginOp(op string, maxDuration time.Duration) (finalized bool, ref *rdpb.ReferencedData, err error) {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	if s.finalized {
		return true, s.ref, s.err
	}

	if maxDuration > 0 {
		s.armTimerLocked(maxDuration, func() {
			log.Warningf("Upload %q: %s did not complete within %v; aborting upload", s.id, op, maxDuration)
			s.setFinalStateLocked(nil, status.Errorf(codes.Aborted, "upload session aborted: CAS did not complete %s within %v", op, maxDuration))
		})
	} else {
		s.stopTimerLocked()
	}
	return false, nil, nil
}

// endOp replaces the operation timer with the idle timer if the upload has not been finalized.
func (s *uploadState) endOp() {
	s.stateMu.Lock()
	defer s.stateMu.Unlock()

	if s.finalized {
		return
	}
	s.armIdleTimerLocked()
}

func (s *uploadState) armIdleTimerLocked() {
	if s.idleTimeout <= 0 {
		s.stopTimerLocked()
		return
	}
	s.armTimerLocked(s.idleTimeout, func() {
		log.Warningf("Upload %q: session timed out after %v of inactivity; aborting upload", s.id, s.idleTimeout)
		s.setFinalStateLocked(nil, status.Error(codes.Aborted, "upload session aborted"))
	})
}

func (s *uploadState) armTimerLocked(d time.Duration, onTimeout func()) {
	s.stopTimerLocked()
	gen := s.timerGen
	s.timer = time.AfterFunc(d, func() {
		s.stateMu.Lock()
		defer s.stateMu.Unlock()

		if s.finalized || gen != s.timerGen {
			return
		}
		onTimeout()
	})
}

func (s *uploadState) stopTimerLocked() {
	s.timerGen++
	if s.timer != nil {
		s.timer.Stop()
		s.timer = nil
	}
}

// finalizedErr returns the error to report for an operation other than Finalize on an upload that
// is already finalized, given the cached error of the upload.
func finalizedErr(err error) error {
	if err != nil {
		return err
	}
	return status.Error(codes.FailedPrecondition, "upload already finalized")
}

type chunkMetadata struct {
	crc32c uint32
	offset int64
	size   int64
}

func (m *chunkMetadata) Equal(other *chunkMetadata) bool {
	if m == nil || other == nil {
		return m == other
	}
	return *m == *other
}

// parseDigest splits a digest of the form "<algo>:<hex>" into its algorithm and hex hash.
func parseDigest(digest string) (string, string, error) {
	algo, hash, ok := strings.Cut(digest, ":")
	if !ok || algo == "" || hash == "" {
		return "", "", status.Errorf(codes.InvalidArgument, "malformed digest %q", digest)
	}
	return algo, hash, nil
}

// verifyDigest verifies that expectedDigest matches computedDigest if expectedDigest is non-empty
// and uses the same algorithm as computedDigest.
func verifyDigest(expectedDigest, computedDigest string) error {
	if expectedDigest == "" {
		return nil
	}
	expectedAlgo, expectedHash, err := parseDigest(expectedDigest)
	if err != nil {
		return err
	}
	computedAlgo, computedHash, err := parseDigest(computedDigest)
	if err != nil {
		return err
	}
	if expectedAlgo == computedAlgo && expectedHash != computedHash {
		return status.Errorf(codes.InvalidArgument, "digest mismatch: expected %s, computed %s", expectedDigest, computedDigest)
	}
	return nil
}
