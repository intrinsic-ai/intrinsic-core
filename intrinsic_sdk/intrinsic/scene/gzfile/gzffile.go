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

// Package gzffile provides utils for GZF files.
package gzffile

import (
	"archive/zip"
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"fmt"
	"hash"
	"io"
	"io/fs"
	"maps"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"

	"google.golang.org/protobuf/proto"

	sopb "intrinsic/scene/proto/v1/scene_object_go_proto"
)

// ErrChunkNotFound indicates a requested chunk is missing from a GZF archive.
var ErrChunkNotFound = errors.New("chunk not found in GZF")

// errInvalidGeometryRef indicates a geometry filename is not a safe local filename.
var errInvalidGeometryRef = errors.New("invalid geometry ref")

// GZF archive and chunk format constants matching the C++ writers in
// intrinsic/scene/gzfile/gzfile.cc, intrinsic/scene/util/scene_object_gzf.cc,
// and intrinsic/geometry/storage/gzf_storage.cc.
const (
	// ArchiveVersion is the GZF file format version stored in the ZIP archive comment.
	ArchiveVersion = "1"

	// GeomChunkPrefix and GeomChunkVersion identify binary v1 ExactGeometry proto chunks.
	GeomChunkPrefix  = "GEOM/"
	GeomChunkVersion = "1"

	// GLTFChunkPrefix and GLTFChunkVersion identify binary glTF (.glb) renderable chunks.
	GLTFChunkPrefix  = "GLTF/"
	GLTFChunkVersion = "0"
)

const (
	// sobjChunkName and sobjChunkVersion identify the binary SceneObject proto chunk.
	sobjChunkName    = "SOBJ/0"
	sobjChunkVersion = "0"

	// expoChunkPrefix identifies legacy V0 geometry chunks.
	expoChunkPrefix = "EXPO/"
)

// ExtractSceneObject unpacks a GZF file into the specified directory.
//
// The geometry files are extracted and named by their hex hashes.
// The SceneObject proto is returned.
func ExtractSceneObject(filename string, dir string) (*sopb.SceneObject, error) {
	r, err := Open(filename)
	if err != nil {
		return nil, err
	}
	defer r.Close()

	return extractSceneObjectReader(r, dir)
}

// Write packs a SceneObject proto and its referenced V1 geometry files from
// geometries into a deterministic GZF zip archive written to w.
// Valid 64-bit hex refs are preserved verbatim. Non-hex relative paths in
// geometries are translated to deterministic 64-bit hex SHA-256 keys in the
// archived SOBJ/0 proto without mutating so.
// geometries may be nil when so references no geometry files.
func Write(w io.Writer, so *sopb.SceneObject, geometries fs.FS) error {
	if w == nil {
		return fmt.Errorf("output writer must not be nil")
	}
	if so == nil {
		return fmt.Errorf("scene object must not be nil")
	}
	chunks, refMap, err := collectV1GZFChunks(so, geometries)
	if err != nil {
		return err
	}
	soToWrite := so
	if len(refMap) > 0 {
		// Clone before rewriting translated geometry refs so the caller's proto is not mutated.
		soToWrite = proto.CloneOf(so)
		rewriteV1GeometryRefs(soToWrite, refMap)
	}
	soBytes, err := proto.MarshalOptions{Deterministic: true}.Marshal(soToWrite)
	if err != nil {
		return fmt.Errorf("failed to marshal SceneObject proto: %w", err)
	}

	allChunks := make([]Chunk, 0, 1+len(chunks))
	allChunks = append(allChunks, Chunk{
		Name:    sobjChunkName,
		Version: sobjChunkVersion,
		Data:    soBytes,
	})
	allChunks = append(allChunks, chunks...)
	return WriteArchive(w, allChunks)
}

func extractSceneObjectReader(r *Reader, dir string) (*sopb.SceneObject, error) {
	soBytes, _, err := r.ReadChunk(sobjChunkName)
	if err != nil {
		return nil, err
	}

	so := &sopb.SceneObject{}
	if err := proto.Unmarshal(soBytes, so); err != nil {
		return nil, fmt.Errorf("failed to unmarshal SceneObject proto: %w", err)
	}

	v0Exact, v0Renderable, v1Exact, v1Renderable := findGeometryRefs(so)
	if err := r.ExtractGeometries(dir, GeometryRefs{
		V0Exact:      v0Exact,
		V0Renderable: v0Renderable,
		V1Exact:      v1Exact,
		V1Renderable: v1Renderable,
	}); err != nil {
		return nil, err
	}

	return so, nil
}

func findGeometryRefs(so *sopb.SceneObject) (v0Exact, v0Renderable, v1Exact, v1Renderable []string) {
	for _, entity := range so.GetEntities() {
		if entity.GetLink() == nil || entity.GetLink().GetGeometryComponent() == nil {
			continue
		}
		gc := entity.GetLink().GetGeometryComponent()
		for _, gcSet := range gc.GetNamedGeometries() {
			// V0 geometries
			for _, g := range gcSet.GetGeometries() {
				refs := g.GetGeometryStorageRefs()
				if refs != nil {
					if refs.GetFingerprint() != "" {
						v0Exact = append(v0Exact, refs.GetFingerprint())
					}
					if refs.GetGeometryRef() != "" {
						v0Exact = append(v0Exact, refs.GetGeometryRef())
					}
					if refs.GetRenderableRef() != "" {
						v0Renderable = append(v0Renderable, refs.GetRenderableRef())
					}
				}
			}
			// V1 geometries
			for _, tg := range gcSet.GetNamedGeometries() {
				g := tg.GetGeometry()
				if g == nil {
					continue
				}
				if g.GetGeoRef() != nil {
					refs := g.GetGeoRef()
					if refs.GetExactGeometryRef() != "" {
						v1Exact = append(v1Exact, refs.GetExactGeometryRef())
					}
					if refs.GetRenderableRef() != "" {
						v1Renderable = append(v1Renderable, refs.GetRenderableRef())
					}
				}
			}
		}
	}
	return uniqueStrings(v0Exact), uniqueStrings(v0Renderable), uniqueStrings(v1Exact), uniqueStrings(v1Renderable)
}

func uniqueStrings(slice []string) []string {
	seen := make(map[string]struct{}, len(slice))
	var out []string
	for _, entry := range slice {
		if _, ok := seen[entry]; !ok {
			seen[entry] = struct{}{}
			out = append(out, entry)
		}
	}
	return out
}

// validateGeometryRef verifies that ref is a safe local filename without path
// separators.
func validateGeometryRef(ref string) error {
	if ref == "" || ref == "." || ref == ".." || strings.ContainsAny(ref, `/\`) || !filepath.IsLocal(ref) {
		return fmt.Errorf("%w %q: must be a local filename without path separators", errInvalidGeometryRef, ref)
	}
	return nil
}

// hexToDec converts a 64-bit unsigned hex string to its base-10 decimal string.
func hexToDec(hexStr string) (string, error) {
	if hexStr == "" {
		return "", fmt.Errorf("empty hex string")
	}
	val, err := strconv.ParseUint(hexStr, 16, 64)
	if err != nil {
		return "", err
	}
	return strconv.FormatUint(val, 10), nil
}

// Chunk describes an entry to write into a GZF archive. When FS is non-nil,
// Path is streamed directly from FS into the archive; otherwise Data is written
// as an in-memory payload. When ExpectedSHA256 is non-nil, the payload digest
// is verified while writing.
type Chunk struct {
	Name           string
	Version        string
	Data           []byte
	FS             fs.FS
	Path           string
	ExpectedSHA256 *[32]byte
}

// GeometryRefs lists geometry file references to extract from a GZF archive.
type GeometryRefs struct {
	V0Exact      []string
	V0Renderable []string
	V1Exact      []string
	V1Renderable []string
}

// Reader provides random-access chunk reading and geometry extraction over a
// GZF ZIP archive.
type Reader struct {
	rc     *zip.ReadCloser
	zipMap map[string]*zip.File
}

// Open opens filename as a GZF archive for reading. Callers must call Close
// when done.
func Open(filename string) (*Reader, error) {
	rc, err := zip.OpenReader(filename)
	if err != nil {
		return nil, fmt.Errorf("failed to open zip reader for %q: %w", filename, err)
	}
	r := NewReader(&rc.Reader)
	r.rc = rc
	return r, nil
}

// NewReader wraps an already-open *zip.Reader as a GZF Reader.
func NewReader(zr *zip.Reader) *Reader {
	if zr == nil {
		return &Reader{}
	}
	zipMap := make(map[string]*zip.File, len(zr.File))
	for _, f := range zr.File {
		zipMap[f.Name] = f
	}
	return &Reader{zipMap: zipMap}
}

// Close closes the underlying archive file if Reader was created by Open.
func (r *Reader) Close() error {
	if r == nil || r.rc == nil {
		return nil
	}
	return r.rc.Close()
}

// ReadChunk reads the payload and entry comment version of chunk name.
func (r *Reader) ReadChunk(name string) ([]byte, string, error) {
	if r == nil {
		return nil, "", fmt.Errorf("GZF reader must not be nil")
	}
	f, ok := r.zipMap[name]
	if !ok {
		return nil, "", fmt.Errorf("%s: %w", name, ErrChunkNotFound)
	}
	rc, err := f.Open()
	if err != nil {
		return nil, "", fmt.Errorf("failed to open %s: %w", name, err)
	}
	defer rc.Close()

	data, err := io.ReadAll(rc)
	if err != nil {
		return nil, "", fmt.Errorf("failed to read %s: %w", name, err)
	}
	return data, f.Comment, nil
}

// extractEntry extracts zipPath from r into destName under root after
// validating that destName is a safe local filename.
func (r *Reader) extractEntry(zipPath string, root *os.Root, destName string) error {
	if r == nil {
		return fmt.Errorf("GZF reader must not be nil")
	}
	if root == nil {
		return fmt.Errorf("destination root must not be nil")
	}
	if err := validateGeometryRef(destName); err != nil {
		return err
	}

	targetFile, ok := r.zipMap[zipPath]
	if !ok {
		return fmt.Errorf("zip entry %q: %w", zipPath, ErrChunkNotFound)
	}

	rc, err := targetFile.Open()
	if err != nil {
		return err
	}
	defer rc.Close()

	out, err := root.Create(destName)
	if err != nil {
		return err
	}
	defer out.Close() // Safety fallback.

	if _, err := io.Copy(out, rc); err != nil {
		return err
	}
	return out.Close() // Explicit close to catch write errors.
}

// ExtractGeometries extracts all referenced V0 and V1 geometry chunks into dir
// using root-confined writes. Empty refs returns nil without opening dir.
func (r *Reader) ExtractGeometries(dir string, refs GeometryRefs) error {
	if r == nil {
		return fmt.Errorf("GZF reader must not be nil")
	}
	v0Exact := uniqueStrings(refs.V0Exact)
	v0Renderable := uniqueStrings(refs.V0Renderable)
	v1Exact := uniqueStrings(refs.V1Exact)
	v1Renderable := uniqueStrings(refs.V1Renderable)

	if len(v0Exact) == 0 && len(v0Renderable) == 0 && len(v1Exact) == 0 && len(v1Renderable) == 0 {
		return nil
	}

	root, err := os.OpenRoot(dir)
	if err != nil {
		return fmt.Errorf("failed to open destination directory %q: %w", dir, err)
	}
	defer root.Close()

	// Extract V1 geometries.
	for _, ref := range v1Exact {
		decKey, err := hexToDec(ref)
		if err != nil {
			return fmt.Errorf("failed to convert hex %q to dec: %w", ref, err)
		}
		if err := r.extractEntry(GeomChunkPrefix+decKey, root, ref); err != nil {
			return fmt.Errorf("failed to extract GEOM chunk for %q: %w", ref, err)
		}
	}
	for _, ref := range v1Renderable {
		decKey, err := hexToDec(ref)
		if err != nil {
			return fmt.Errorf("failed to convert hex %q to dec: %w", ref, err)
		}
		if err := r.extractEntry(GLTFChunkPrefix+decKey, root, ref); err != nil {
			return fmt.Errorf("failed to extract GLTF chunk for %q: %w", ref, err)
		}
	}

	// Extract V0 geometries.
	for _, ref := range v0Exact {
		if err := r.extractEntry(expoChunkPrefix+ref, root, ref); err != nil {
			return fmt.Errorf("failed to extract EXPO chunk for %q: %w", ref, err)
		}
	}
	for _, ref := range v0Renderable {
		if err := r.extractEntry(expoChunkPrefix+ref, root, ref); err != nil {
			return fmt.Errorf("failed to extract EXPO chunk for %q: %w", ref, err)
		}
	}

	return nil
}

type stagedChunk struct {
	chunk  Chunk
	ref    string
	sha256 [32]byte
}

// decKeyOwner records which chunk namespace (GEOM/ vs GLTF/) first claimed a
// decimal key. Extraction writes both namespaces into the same flat output
// directory keyed by hex ID, so exact and renderable chunks cannot share a key
// without overwriting each other on extract.
type decKeyOwner struct {
	prefix string
	ref    string
}

// ChunkCollector plans V1 geometry chunks for a GZF archive, enforcing content
// deduplication, cross-namespace key collision checks, and non-hex ref rewrites.
//
// Filesystem-backed chunks use a two-pass streaming design to avoid buffering
// geometry files in memory while still producing deterministic archives:
//   - Pass 1 (StageFSRef) hashes each referenced file to translate non-hex
//     paths into 64-bit hex keys for RefMap, deduplicate identical files, and
//     reject key collisions before writing anything to the archive.
//   - Pass 2 (WriteArchive) streams each staged chunk into the ZIP in sorted
//     order and re-checks its SHA-256 against pass 1 to catch concurrent edits.
type ChunkCollector struct {
	geometries fs.FS
	byName     map[string]stagedChunk
	byDecKey   map[string]decKeyOwner
	refMap     map[string]string
}

// NewChunkCollector creates a ChunkCollector for staging V1 geometry chunks.
// geometries may be nil when only StageHashedBytes will be called.
func NewChunkCollector(geometries fs.FS, capacity int) *ChunkCollector {
	return &ChunkCollector{
		geometries: geometries,
		byName:     make(map[string]stagedChunk, capacity),
		byDecKey:   make(map[string]decKeyOwner, capacity),
		refMap:     make(map[string]string),
	}
}

func (c *ChunkCollector) stageChunk(chunkPrefix, chunkVersion, decKey, ref string, data []byte, fsys fs.FS, path string, expectedSHA256 *[32]byte, sum [32]byte) error {
	if c == nil {
		return fmt.Errorf("chunk collector must not be nil")
	}
	if !strings.HasSuffix(chunkPrefix, "/") {
		return fmt.Errorf("invalid chunk prefix %q: must have format <4-char-ID>/", chunkPrefix)
	}
	name := chunkPrefix + decKey
	if err := validateChunkName(name); err != nil {
		return err
	}
	if err := validateChunkVersion(chunkVersion); err != nil {
		return err
	}
	if c.byName == nil {
		c.byName = make(map[string]stagedChunk)
	}
	if c.byDecKey == nil {
		c.byDecKey = make(map[string]decKeyOwner)
	}
	// Reject exact and renderable refs sharing a key because extraction writes
	// both GEOM/ and GLTF/ entries into one flat directory.
	if prev, exists := c.byDecKey[decKey]; exists && prev.prefix != chunkPrefix {
		return fmt.Errorf("exact and renderable geometry references %q and %q share resolved key %q", prev.ref, ref, decKey)
	}
	// Deduplicate refs mapping to the same chunk when their content matches;
	// reject distinct payloads that collide on the same chunk name (e.g. "0a" vs "a").
	if existing, dup := c.byName[name]; dup {
		if existing.sha256 != sum {
			return fmt.Errorf("geometry references %q and %q collide on chunk %q", existing.ref, ref, name)
		}
		if existing.chunk.Version != chunkVersion {
			return fmt.Errorf("geometry references %q and %q collide on chunk %q with different versions (%q vs %q)", existing.ref, ref, name, existing.chunk.Version, chunkVersion)
		}
		return nil
	}
	c.byName[name] = stagedChunk{
		chunk: Chunk{
			Name:           name,
			Version:        chunkVersion,
			Data:           data,
			FS:             fsys,
			Path:           path,
			ExpectedSHA256: expectedSHA256,
		},
		ref:    ref,
		sha256: sum,
	}
	c.byDecKey[decKey] = decKeyOwner{prefix: chunkPrefix, ref: ref}
	return nil
}

// StageHashedBytes hashes data with SHA-256, derives its 64-bit hex and decimal
// keys, stages a copy of the chunk for in-memory writing, and returns the hex key.
func (c *ChunkCollector) StageHashedBytes(chunkPrefix, chunkVersion, ref string, data []byte) (string, error) {
	if c == nil {
		return "", fmt.Errorf("chunk collector must not be nil")
	}
	copied := slices.Clone(data)
	sum := sha256.Sum256(copied)
	hexKey, decKey := SHA256Key(sum)
	expected := sum
	if err := c.stageChunk(chunkPrefix, chunkVersion, decKey, ref, copied, nil, "", &expected, sum); err != nil {
		return "", err
	}
	return hexKey, nil
}

// StageFSRef hashes ref from the collector's filesystem, translates non-hex
// relative paths into deterministic 64-bit hex keys recorded in RefMap, and
// stages the file for streaming into the archive.
func (c *ChunkCollector) StageFSRef(chunkPrefix, chunkVersion, ref string) error {
	if c == nil {
		return fmt.Errorf("chunk collector must not be nil")
	}
	if strings.Contains(ref, "://") {
		return fmt.Errorf("remote URI geometry reference %q is not supported by Write (expected a local relative path)", ref)
	}
	if c.geometries == nil {
		return fmt.Errorf("geometries filesystem must not be nil when staging geometry file %q", ref)
	}
	sum, err := hashFSFile(c.geometries, ref)
	if err != nil {
		return err
	}
	// GZF chunk keys must be decimal uint64 values (matching C++ gzf_storage).
	// Keep valid 64-bit hex refs as-is; hash non-hex relative paths to a
	// deterministic 64-bit key and record the rewrite for the root proto.
	decKey, err := hexToDec(ref)
	needsRewrite := err != nil
	var rewrittenHexKey string
	if needsRewrite {
		rewrittenHexKey, decKey = SHA256Key(sum)
	}
	expected := sum
	if err := c.stageChunk(chunkPrefix, chunkVersion, decKey, ref, nil, c.geometries, ref, &expected, sum); err != nil {
		return err
	}
	if needsRewrite {
		if c.refMap == nil {
			c.refMap = make(map[string]string)
		}
		c.refMap[ref] = rewrittenHexKey
	}
	return nil
}

// RefMap returns the mapping from non-hex relative paths staged via StageFSRef
// to their rewritten 64-bit hex keys.
func (c *ChunkCollector) RefMap() map[string]string {
	if c == nil {
		return nil
	}
	return maps.Clone(c.refMap)
}

// Chunks returns the staged chunks sorted by chunk name for deterministic GZF
// output.
func (c *ChunkCollector) Chunks() []Chunk {
	if c == nil {
		return nil
	}
	chunks := make([]Chunk, 0, len(c.byName))
	for _, name := range slices.Sorted(maps.Keys(c.byName)) {
		chunk := c.byName[name].chunk
		chunk.Data = slices.Clone(chunk.Data)
		if chunk.ExpectedSHA256 != nil {
			expected := *chunk.ExpectedSHA256
			chunk.ExpectedSHA256 = &expected
		}
		chunks = append(chunks, chunk)
	}
	return chunks
}

// collectV1GZFChunks gathers and deduplicates V1 geometry chunks and non-hex ref rewrites.
func collectV1GZFChunks(so *sopb.SceneObject, geometries fs.FS) ([]Chunk, map[string]string, error) {
	v0Exact, v0Renderable, v1Exact, v1Renderable := findGeometryRefs(so)
	if len(v0Exact) > 0 || len(v0Renderable) > 0 {
		return nil, nil, fmt.Errorf("legacy V0 geometry references are not supported by Write")
	}
	if len(v1Exact) == 0 && len(v1Renderable) == 0 {
		return nil, nil, nil
	}
	// Checked after the empty-refs return because geometries may be nil when so
	// has no geometry refs (e.g., primitive-only SceneObjects).
	if geometries == nil {
		return nil, nil, fmt.Errorf("geometries filesystem must not be nil when SceneObject references geometry files")
	}
	// Sort refs before collection so collision error messages are deterministic
	// despite Go map iteration order in findGeometryRefs.
	slices.Sort(v1Exact)
	slices.Sort(v1Renderable)

	collector := NewChunkCollector(geometries, len(v1Exact)+len(v1Renderable))
	for _, ref := range v1Exact {
		if err := collector.StageFSRef(GeomChunkPrefix, GeomChunkVersion, ref); err != nil {
			return nil, nil, err
		}
	}
	for _, ref := range v1Renderable {
		if err := collector.StageFSRef(GLTFChunkPrefix, GLTFChunkVersion, ref); err != nil {
			return nil, nil, err
		}
	}

	return collector.Chunks(), collector.RefMap(), nil
}

// hashFSFile computes the SHA-256 digest of ref in fsys.
func hashFSFile(fsys fs.FS, ref string) ([32]byte, error) {
	if !fs.ValidPath(ref) {
		return [32]byte{}, fmt.Errorf("failed to read geometry file %q: %w", ref, fs.ErrInvalid)
	}
	f, err := fsys.Open(ref)
	if err != nil {
		return [32]byte{}, fmt.Errorf("failed to read geometry file %q: %w", ref, err)
	}
	defer f.Close()
	h := sha256.New()
	if _, err := io.Copy(h, f); err != nil {
		return [32]byte{}, fmt.Errorf("failed to read geometry file %q: %w", ref, err)
	}
	var sum [32]byte
	h.Sum(sum[:0])
	return sum, nil
}

// rewriteV1GeometryRefs replaces non-hex V1 geometry references in so using refMap.
func rewriteV1GeometryRefs(so *sopb.SceneObject, refMap map[string]string) {
	for _, entity := range so.GetEntities() {
		gc := entity.GetLink().GetGeometryComponent()
		if gc == nil {
			continue
		}
		for _, gcSet := range gc.GetNamedGeometries() {
			for _, tg := range gcSet.GetNamedGeometries() {
				refs := tg.GetGeometry().GetGeoRef()
				if refs == nil {
					continue
				}
				if mapped, ok := refMap[refs.GetExactGeometryRef()]; ok {
					refs.ExactGeometryRef = mapped
				}
				if mapped, ok := refMap[refs.GetRenderableRef()]; ok {
					refs.RenderableRef = mapped
				}
			}
		}
	}
}

// createZipEntry adds a deterministic deflated zip entry header with a zero
// timestamp, storing chunkVersion in the ZIP entry comment as required by GZF.
func createZipEntry(zw *zip.Writer, name, chunkVersion string) (io.Writer, error) {
	hdr := &zip.FileHeader{
		Name:    name,
		Comment: chunkVersion,
		Method:  zip.Deflate,
	}
	w, err := zw.CreateHeader(hdr)
	if err != nil {
		return nil, fmt.Errorf("failed to create zip entry %q: %w", name, err)
	}
	return w, nil
}

// writeZipEntry creates a zip entry and writes data into it.
func writeZipEntry(zw *zip.Writer, name, chunkVersion string, data []byte) error {
	w, err := createZipEntry(zw, name, chunkVersion)
	if err != nil {
		return err
	}
	if _, err := w.Write(data); err != nil {
		return fmt.Errorf("failed to write zip entry %q: %w", name, err)
	}
	return nil
}

// writeChunkFromFS streams chunk.Path from chunk.FS into zw and verifies its digest
// when chunk.ExpectedSHA256 is non-nil.
func writeChunkFromFS(zw *zip.Writer, c Chunk) error {
	if !fs.ValidPath(c.Path) {
		return fmt.Errorf("failed to read geometry file %q: %w", c.Path, fs.ErrInvalid)
	}
	f, err := c.FS.Open(c.Path)
	if err != nil {
		return fmt.Errorf("failed to read geometry file %q: %w", c.Path, err)
	}
	defer f.Close()
	w, err := createZipEntry(zw, c.Name, c.Version)
	if err != nil {
		return err
	}
	var r io.Reader = f
	var h hash.Hash
	if c.ExpectedSHA256 != nil {
		h = sha256.New()
		r = io.TeeReader(f, h)
	}
	if _, err := io.Copy(w, r); err != nil {
		return fmt.Errorf("failed to write zip entry %q: %w", c.Name, err)
	}
	if h != nil {
		if [32]byte(h.Sum(nil)) != *c.ExpectedSHA256 {
			return fmt.Errorf("geometry file %q changed while writing GZF archive", c.Path)
		}
	}
	return nil
}

// validateChunkName verifies that name follows the C++ GZFile "<4-char-ID>/<key>"
// naming convention (4 printable ASCII bytes, single '/', non-empty key).
func validateChunkName(name string) error {
	if name == "" {
		return fmt.Errorf("chunk name must not be empty")
	}
	chunkID, key, ok := strings.Cut(name, "/")
	if !ok || strings.Contains(key, "/") || len(chunkID) != 4 || key == "" {
		return fmt.Errorf("invalid chunk name %q: must have format <4-char-ID>/<key>", name)
	}
	for i := 0; i < len(chunkID); i++ {
		if chunkID[i] < 0x20 || chunkID[i] > 0x7e {
			return fmt.Errorf("invalid chunk name %q: chunk ID must be printable ASCII", name)
		}
	}
	return nil
}

// validateChunkVersion verifies that version is a base-10 uint32 string, matching
// C++ GZFile::GetChunkByIx version parsing.
func validateChunkVersion(version string) error {
	if _, err := strconv.ParseUint(version, 10, 32); err != nil {
		return fmt.Errorf("invalid chunk version %q: must be an unsigned 32-bit integer", version)
	}
	return nil
}

// WriteArchive writes chunks in order into a deterministic GZF ZIP archive
// with archive version ArchiveVersion.
func WriteArchive(w io.Writer, chunks []Chunk) error {
	if w == nil {
		return fmt.Errorf("output writer must not be nil")
	}
	seen := make(map[string]struct{}, len(chunks))
	for _, chunk := range chunks {
		if err := validateChunkName(chunk.Name); err != nil {
			return err
		}
		if err := validateChunkVersion(chunk.Version); err != nil {
			return err
		}
		if _, dup := seen[chunk.Name]; dup {
			return fmt.Errorf("duplicate chunk name %q", chunk.Name)
		}
		if chunk.FS != nil && !fs.ValidPath(chunk.Path) {
			return fmt.Errorf("failed to read geometry file %q: %w", chunk.Path, fs.ErrInvalid)
		}
		if chunk.FS == nil && chunk.ExpectedSHA256 != nil && sha256.Sum256(chunk.Data) != *chunk.ExpectedSHA256 {
			return fmt.Errorf("chunk %q data changed while writing GZF archive", chunk.Name)
		}
		seen[chunk.Name] = struct{}{}
	}

	zw := zip.NewWriter(w)
	// GZF stores the file format version in the ZIP archive comment.
	if err := zw.SetComment(ArchiveVersion); err != nil {
		return fmt.Errorf("failed to set GZF archive comment: %w", err)
	}
	for _, chunk := range chunks {
		if chunk.FS != nil {
			if err := writeChunkFromFS(zw, chunk); err != nil {
				return err
			}
			continue
		}
		if err := writeZipEntry(zw, chunk.Name, chunk.Version, chunk.Data); err != nil {
			return err
		}
	}
	if err := zw.Close(); err != nil {
		return fmt.Errorf("failed to close GZF zip writer: %w", err)
	}
	return nil
}

// SHA256Key derives the 64-bit lowercase hex and base-10 decimal GZF geometry
// keys from the leading 8 big-endian bytes of sum.
func SHA256Key(sum [32]byte) (hexKey, decKey string) {
	val := binary.BigEndian.Uint64(sum[:8])
	return strconv.FormatUint(val, 16), strconv.FormatUint(val, 10)
}
