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

// Package sceneobjectdirectory reads unpacked SceneObject directories.
package sceneobjectdirectory

import (
	"errors"
	"fmt"
	"io/fs"

	"intrinsic/util/proto/registryutil"

	"google.golang.org/protobuf/encoding/prototext"

	sopb "intrinsic/scene/proto/v1/scene_object_go_proto"

	descriptorpb "google.golang.org/protobuf/types/descriptorpb"
)

const (
	sceneObjectPbtxtFilename = "scene_object.pbtxt"
	sceneObjectGeometriesDir = "geometries"
)

// Directory holds a deserialized SceneObject directory and an fs.FS rooted at
// its geometries/ subdirectory (nil if geometries/ does not exist).
type Directory struct {
	SceneObject *sopb.SceneObject
	Geometries  fs.FS
}

// Read loads a SceneObject directory from fsys containing scene_object.pbtxt
// and optional geometries/. When fds is non-nil, it is used to resolve
// expanded google.protobuf.Any messages in scene_object.pbtxt.
func Read(fsys fs.FS, fds *descriptorpb.FileDescriptorSet) (*Directory, error) {
	if fsys == nil {
		return nil, fmt.Errorf("scene object filesystem must not be nil")
	}

	pbtxtBytes, err := fs.ReadFile(fsys, sceneObjectPbtxtFilename)
	if err != nil {
		return nil, fmt.Errorf("reading %q: %w", sceneObjectPbtxtFilename, err)
	}

	var unmarshalOpts prototext.UnmarshalOptions
	if fds != nil {
		types, err := registryutil.NewTypesFromFileDescriptorSet(fds)
		if err != nil {
			return nil, fmt.Errorf("building descriptor registry: %w", err)
		}
		unmarshalOpts.Resolver = types
	}

	so := &sopb.SceneObject{}
	if err := unmarshalOpts.Unmarshal(pbtxtBytes, so); err != nil {
		return nil, fmt.Errorf("parsing %q: %w", sceneObjectPbtxtFilename, err)
	}

	geometriesFS, err := openOptionalGeometries(fsys)
	if err != nil {
		return nil, err
	}

	return &Directory{
		SceneObject: so,
		Geometries:  geometriesFS,
	}, nil
}

// openOptionalGeometries returns an fs.FS rooted at geometries/ if present, or (nil, nil) if absent.
func openOptionalGeometries(fsys fs.FS) (fs.FS, error) {
	info, err := fs.Stat(fsys, sceneObjectGeometriesDir)
	if errors.Is(err, fs.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, fmt.Errorf("statting %q: %w", sceneObjectGeometriesDir, err)
	}
	if !info.IsDir() {
		return nil, fmt.Errorf("%q is not a directory", sceneObjectGeometriesDir)
	}
	sub, err := fs.Sub(fsys, sceneObjectGeometriesDir)
	if err != nil {
		return nil, fmt.Errorf("opening %q subdirectory: %w", sceneObjectGeometriesDir, err)
	}
	return sub, nil
}
