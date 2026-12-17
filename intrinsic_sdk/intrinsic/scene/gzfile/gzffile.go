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

var errInvalidGeometryRef = errors.New("invalid geometry ref")

// GZF archive and chunk format constants matching the C++ writers in
// intrinsic/scene/gzfile/gzfile.cc, intrinsic/scene/util/scene_object_gzf.cc,
// and intrinsic/geometry/storage/gzf_storage.cc.
const (
	// gzfArchiveVersion is the GZF file format version stored in the ZIP archive comment.
	gzfArchiveVersion = "1"

	// sobjChunkName and sobjChunkVersion identify the binary SceneObject proto chunk.
	sobjChunkName    = "SOBJ/0"
	sobjChunkVersion = "0"

	// geomChunkPrefix and geomChunkVersion identify binary v1 ExactGeometry proto chunks.
	geomChunkPrefix  = "GEOM/"
	geomChunkVersion = "1"

	// gltfChunkPrefix and gltfChunkVersion identify binary glTF (.glb) renderable chunks.
	gltfChunkPrefix  = "GLTF/"
	gltfChunkVersion = "0"
)

// ExtractSceneObject unpacks a GZF file into the specified directory.
//
// The geometry files are extracted and named by their hex hashes.
// The SceneObject proto is returned.
func ExtractSceneObject(filename string, dir string) (*sopb.SceneObject, error) {
	r, err := zip.OpenReader(filename)
	if err != nil {
		return nil, fmt.Errorf("failed to open zip reader for %q: %w", filename, err)
	}
	defer r.Close()

	return extractSceneObject(&r.Reader, dir)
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

	zw := zip.NewWriter(w)
	// GZF stores the file format version in the ZIP archive comment.
	if err := zw.SetComment(gzfArchiveVersion); err != nil {
		return fmt.Errorf("failed to set GZF archive comment: %w", err)
	}
	if err := writeZipEntry(zw, sobjChunkName, sobjChunkVersion, soBytes); err != nil {
		return err
	}
	for _, chunk := range chunks {
		if err := writeChunkFromFS(zw, chunk, geometries); err != nil {
			return err
		}
	}
	if err := zw.Close(); err != nil {
		return fmt.Errorf("failed to close GZF zip writer: %w", err)
	}
	return nil
}

func extractSceneObject(zipReader *zip.Reader, dir string) (*sopb.SceneObject, error) {
	zipMap := make(map[string]*zip.File)
	for _, f := range zipReader.File {
		zipMap[f.Name] = f
	}

	// Extract and parse the SceneObject manifest.
	soFile, ok := zipMap["SOBJ/0"]
	if !ok {
		return nil, fmt.Errorf("SOBJ/0 not found in GZF")
	}

	rc, err := soFile.Open()
	if err != nil {
		return nil, fmt.Errorf("failed to open SOBJ/0: %w", err)
	}
	defer rc.Close()

	soBytes, err := io.ReadAll(rc)
	if err != nil {
		return nil, fmt.Errorf("failed to read SOBJ/0: %w", err)
	}

	so := &sopb.SceneObject{}
	if err := proto.Unmarshal(soBytes, so); err != nil {
		return nil, fmt.Errorf("failed to unmarshal SceneObject proto: %w", err)
	}

	// Find the geometry refs.
	v0Exact, v0Renderable, v1Exact, v1Renderable := findGeometryRefs(so)
	if len(v0Exact) == 0 && len(v0Renderable) == 0 && len(v1Exact) == 0 && len(v1Renderable) == 0 {
		return so, nil
	}

	root, err := os.OpenRoot(dir)
	if err != nil {
		return nil, fmt.Errorf("failed to open destination directory %q: %w", dir, err)
	}
	defer root.Close()

	// Extract V1 geometries.
	for _, ref := range v1Exact {
		decKey, err := hexToDec(ref)
		if err != nil {
			return nil, fmt.Errorf("failed to convert hex %q to dec: %w", ref, err)
		}
		if err := extractZipEntry(zipMap, "GEOM/"+decKey, root, ref); err != nil {
			return nil, fmt.Errorf("failed to extract GEOM chunk for %q: %w", ref, err)
		}
	}
	for _, ref := range v1Renderable {
		decKey, err := hexToDec(ref)
		if err != nil {
			return nil, fmt.Errorf("failed to convert hex %q to dec: %w", ref, err)
		}
		if err := extractZipEntry(zipMap, "GLTF/"+decKey, root, ref); err != nil {
			return nil, fmt.Errorf("failed to extract GLTF chunk for %q: %w", ref, err)
		}
	}

	// Extract V0 geometries.
	for _, ref := range v0Exact {
		if err := extractZipEntry(zipMap, "EXPO/"+ref, root, ref); err != nil {
			return nil, fmt.Errorf("failed to extract EXPO chunk for %q: %w", ref, err)
		}
	}
	for _, ref := range v0Renderable {
		if err := extractZipEntry(zipMap, "EXPO/"+ref, root, ref); err != nil {
			return nil, fmt.Errorf("failed to extract EXPO chunk for %q: %w", ref, err)
		}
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
	return unique(v0Exact), unique(v0Renderable), unique(v1Exact), unique(v1Renderable)
}

func unique(slice []string) []string {
	keys := make(map[string]bool)
	list := []string{}
	for _, entry := range slice {
		if _, value := keys[entry]; !value {
			keys[entry] = true
			list = append(list, entry)
		}
	}
	return list
}

func validateGeometryRef(ref string) error {
	if ref == "" || ref == "." || ref == ".." || strings.ContainsAny(ref, `/\`) || !filepath.IsLocal(ref) {
		return fmt.Errorf("%w %q: must be a local filename without path separators", errInvalidGeometryRef, ref)
	}
	return nil
}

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

func extractZipEntry(zipMap map[string]*zip.File, zipPath string, root *os.Root, ref string) error {
	if err := validateGeometryRef(ref); err != nil {
		return err
	}

	targetFile, ok := zipMap[zipPath]
	if !ok {
		return fmt.Errorf("zip entry %q not found", zipPath)
	}

	rc, err := targetFile.Open()
	if err != nil {
		return err
	}
	defer rc.Close()

	out, err := root.Create(ref)
	if err != nil {
		return err
	}
	defer out.Close() // Safety fallback.

	_, err = io.Copy(out, rc)
	if err != nil {
		return err
	}
	return out.Close() // Explicit close to catch write errors.
}

// Write uses a two-pass streaming design to avoid buffering all geometry files
// in memory while still producing a deterministic GZF archive:
//   - Pass 1 (collectV1GZFChunks) hashes each referenced file to translate
//     non-hex paths into 64-bit hex keys for SOBJ/0, deduplicate identical
//     files, and reject key collisions before writing anything to w.
//   - Pass 2 (writeChunkFromFS) streams each staged chunk into the ZIP in
//     sorted order and re-checks its SHA-256 against pass 1 to catch concurrent
//     file edits.

// gzfChunk holds a staged GZF geometry zip entry and the SHA-256 digest
// recorded in pass 1 for deduplication and pass-2 mutation detection.
type gzfChunk struct {
	name    string
	version string
	ref     string
	sha256  [32]byte
}

// decKeyOwner records which chunk namespace (GEOM/ vs GLTF/) first claimed a
// decimal key. ExtractSceneObject writes both namespaces into the same flat
// output directory keyed by hex ID, so exact and renderable chunks cannot share
// a key without overwriting each other on extract.
type decKeyOwner struct {
	prefix string
	ref    string
}

// gzfChunkCollector builds the pass-1 chunk plan, tracking chunk deduplication,
// cross-namespace key collisions, and non-hex ref rewrites for SOBJ/0.
type gzfChunkCollector struct {
	geometries fs.FS
	byName     map[string]gzfChunk
	byDecKey   map[string]decKeyOwner
	refMap     map[string]string
}

// addRef hashes ref from geometries, validates key ownership, and stages its GZF chunk.
func (c *gzfChunkCollector) addRef(chunkPrefix, chunkVersion, ref string) error {
	if strings.Contains(ref, "://") {
		return fmt.Errorf("remote URI geometry reference %q is not supported by Write (expected a local relative path)", ref)
	}
	sum, err := hashFSFile(c.geometries, ref)
	if err != nil {
		return err
	}
	// GZF chunk keys must be decimal uint64 values (matching C++ gzf_storage).
	// Keep valid 64-bit hex refs as-is; hash non-hex relative paths to a
	// deterministic 64-bit key and record the rewrite for SOBJ/0.
	decKey, err := hexToDec(ref)
	if err != nil {
		val := binary.BigEndian.Uint64(sum[:8])
		c.refMap[ref] = strconv.FormatUint(val, 16)
		decKey = strconv.FormatUint(val, 10)
	}
	// Reject exact and renderable refs sharing a key because extraction writes
	// both GEOM/ and GLTF/ entries into one flat directory.
	if prev, exists := c.byDecKey[decKey]; exists && prev.prefix != chunkPrefix {
		return fmt.Errorf("exact and renderable geometry references %q and %q share resolved key %q", prev.ref, ref, decKey)
	}
	// Deduplicate refs mapping to the same chunk when their content matches;
	// reject distinct files that collide on the same chunk name (e.g. "0a" vs "a").
	name := chunkPrefix + decKey
	if existing, dup := c.byName[name]; dup {
		if existing.sha256 != sum {
			return fmt.Errorf("geometry references %q and %q collide on chunk %q", existing.ref, ref, name)
		}
		return nil
	}
	c.byName[name] = gzfChunk{name: name, version: chunkVersion, ref: ref, sha256: sum}
	c.byDecKey[decKey] = decKeyOwner{prefix: chunkPrefix, ref: ref}
	return nil
}

// collectV1GZFChunks gathers and deduplicates V1 geometry chunks and non-hex ref rewrites.
func collectV1GZFChunks(so *sopb.SceneObject, geometries fs.FS) ([]gzfChunk, map[string]string, error) {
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

	n := len(v1Exact) + len(v1Renderable)
	collector := &gzfChunkCollector{
		geometries: geometries,
		byName:     make(map[string]gzfChunk, n),
		byDecKey:   make(map[string]decKeyOwner, n),
		refMap:     make(map[string]string),
	}
	for _, ref := range v1Exact {
		if err := collector.addRef(geomChunkPrefix, geomChunkVersion, ref); err != nil {
			return nil, nil, err
		}
	}
	for _, ref := range v1Renderable {
		if err := collector.addRef(gltfChunkPrefix, gltfChunkVersion, ref); err != nil {
			return nil, nil, err
		}
	}

	// Emit chunks in sorted entry-name order for byte-for-byte deterministic ZIP output.
	chunks := make([]gzfChunk, 0, len(collector.byName))
	for _, name := range slices.Sorted(maps.Keys(collector.byName)) {
		chunks = append(chunks, collector.byName[name])
	}
	return chunks, collector.refMap, nil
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

// writeChunkFromFS streams a geometry file from geometries into zw and verifies its digest.
func writeChunkFromFS(zw *zip.Writer, c gzfChunk, geometries fs.FS) error {
	f, err := geometries.Open(c.ref)
	if err != nil {
		return fmt.Errorf("failed to read geometry file %q: %w", c.ref, err)
	}
	defer f.Close()
	w, err := createZipEntry(zw, c.name, c.version)
	if err != nil {
		return err
	}
	h := sha256.New()
	if _, err := io.Copy(w, io.TeeReader(f, h)); err != nil {
		return fmt.Errorf("failed to write zip entry %q: %w", c.name, err)
	}
	if [32]byte(h.Sum(nil)) != c.sha256 {
		return fmt.Errorf("geometry file %q changed while writing GZF archive", c.ref)
	}
	return nil
}
