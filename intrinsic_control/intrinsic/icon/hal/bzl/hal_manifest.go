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

// hal_manifest validates and completes a partially filled out manifest for
// hardware modules.
package main

import (
	"bytes"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"text/template"

	"intrinsic/production/intrinsic"
	intrinsicflag "intrinsic/util/flag"

	log "github.com/golang/glog"
	"google.golang.org/protobuf/encoding/prototext"

	smpb "intrinsic/assets/services/proto/service_manifest_go_proto"

	_ "embed"
)

// LINT.IfChange
const intrinsicIconPath = "/tmp/intrinsic_icon"

// LINT.ThenChange(//intrinsic_control/intrinsic/icon/hal/hardware_interface_utils.cc)

var (
	image                     = flag.String("image", "", "The image archive file to be included")
	imageSim                  = flag.String("image_sim", "", "The image archive file to be included for sim, if applicable")
	manifest                  = flag.String("manifest", "", "A textproto file containing the manifest for the HAL asset")
	output                    = flag.String("output", "-", "Output file name")
	providesServiceInspection = flag.Bool("provides_service_inspection", false, "Whether or not the hardware module provides service inspection")
	serviceProtoPrefixes      = intrinsicflag.MultiString("service_proto_prefix", nil, "Output file name")
	requiresEtherlab          = flag.Bool("requires_etherlab", false, "Whether or not the hardware module requires an EtherLab main-device from ethercat-device-plugin")
	requiresRTPCNode          = flag.Bool("requires_rtpc_node", false, "Whether or not the hardware module requires an RTPC Node")
	//go:embed hal_service_manifest.textproto.tmpl
	serviceManifestTemplateText string
	serviceManifestTemplate     = template.Must(template.New("manifest").Parse(serviceManifestTemplateText))
)

// validatePartial does validation on the partial manifest provided by the
// user.  This can ensure that user provided parts won't be unexpectedly
// overwritten or duplicated or that some fields match expectations for the
// manifest type.
func validatePartial(partial []byte) error {
	sm := &smpb.ServiceManifest{}
	if err := prototext.Unmarshal(partial, sm); err != nil {
		return fmt.Errorf("unable to parse manifest: %v", err)
	}
	if sm.GetServiceDef() != nil {
		return fmt.Errorf("manifest specifies a service_def, but that will be overwritten")
	}
	if sm.GetAssets() != nil {
		return fmt.Errorf("manifest specifies assets, but overwritten")
	}
	if sm.GetMetadata() == nil {
		return fmt.Errorf("manifest does not specify metadata")
	}
	return nil
}

// validateFull does validation on the full manifest after it is created
// using the template.
func validateFull(full []byte) error {
	// Parse the completed template to ensure we're always generating a valid
	// manifest.
	sm := &smpb.ServiceManifest{}
	if err := prototext.Unmarshal(full, sm); err != nil {
		return fmt.Errorf("unable to parse: %v", err)
	}
	return nil
}

// fileBaseLeaveEmpty returns the basename of the file, unless the string is
// empty, in which case it's left unchanged.  Otherwise an unspecified flag may
// be interpreted as the path ".".
func fileBaseLeaveEmpty(filename string) string {
	if filename == "" {
		return ""
	}
	return filepath.Base(filename)
}

type resourceLimit struct {
	Key   string
	Value string
}

// resourceLimitFlags groups device-plugin flags for a hardware module.
type resourceLimitFlags struct {
	requiresEtherlab bool
}

type manifestTemplateData struct {
	PartialManifest           string
	Image                     string
	ImageSim                  string
	ProvidesServiceInspection bool
	RequiresRTPC              bool
	ResourceLimits            []resourceLimit
	ServiceProtoPrefixes      []string
	IntrinsicIconPath         string
}

// buildResourceLimits returns the Kubernetes device-plugin resource limits
// requested by the hardware module flags.
func buildResourceLimits(flags resourceLimitFlags) []resourceLimit {
	var limits []resourceLimit
	if flags.requiresEtherlab {
		limits = append(limits, resourceLimit{
			Key:   "etherlab.intrinsic.ai/ethercat-main-device",
			Value: "1",
		})
	}
	return limits
}

func halManifest() error {
	if *image == "" {
		return fmt.Errorf("image file not specified")
	}
	if *manifest == "" {
		return fmt.Errorf("manifest file not specified")
	}
	if *output == "" {
		return fmt.Errorf("output file not specified")
	}

	partialManifest, err := os.ReadFile(*manifest)
	if err != nil {
		return fmt.Errorf("unable to load metadata: %v", err)
	}

	if err := validatePartial(partialManifest); err != nil {
		return fmt.Errorf("manifest was invalid: %v\n%v", err, string(partialManifest))
	}

	var outFile *os.File
	if *output == "-" {
		outFile = os.Stdout
	} else {
		outFile, err = os.Create(*output)
		if err != nil {
			return fmt.Errorf("unable to open %q: %v", *output, err)
		}
	}
	defer outFile.Close()

	limitFlags := resourceLimitFlags{
		requiresEtherlab: *requiresEtherlab,
	}
	data := manifestTemplateData{
		// The bundle rule always puts the files into the root of the archive,
		// so just take the base image the filename here.
		Image:                     fileBaseLeaveEmpty(*image),
		ImageSim:                  fileBaseLeaveEmpty(*imageSim),
		PartialManifest:           string(partialManifest),
		ProvidesServiceInspection: *providesServiceInspection,
		RequiresRTPC:              *requiresRTPCNode,
		ResourceLimits:            buildResourceLimits(limitFlags),
		ServiceProtoPrefixes:      *serviceProtoPrefixes,
		IntrinsicIconPath:         intrinsicIconPath,
	}

	var b bytes.Buffer
	if err = serviceManifestTemplate.Execute(&b, &data); err != nil {
		return fmt.Errorf("unable to format template: %v", err)
	}

	if err := validateFull(b.Bytes()); err != nil {
		return fmt.Errorf("invalid full manifest, file a bug with assets: %v\n%v", err, b.String())
	}

	if _, err := outFile.Write(b.Bytes()); err != nil {
		return fmt.Errorf("unable to write out manifest: %v", err)
	}
	return nil
}

func main() {
	intrinsic.Init()
	if err := halManifest(); err != nil {
		log.Exitf("Unable to create manifest: %v", err)
	}
}
