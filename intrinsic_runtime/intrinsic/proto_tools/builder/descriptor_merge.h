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

#ifndef INTRINSIC_PROTO_TOOLS_BUILDER_DESCRIPTOR_MERGE_H_
#define INTRINSIC_PROTO_TOOLS_BUILDER_DESCRIPTOR_MERGE_H_

#include <string>
#include <string_view>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/container/btree_map.h"
#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.pb.h"
#include "intrinsic/util/status/extended_status.pb.h"

namespace intrinsic::executive {

// Input of PartiallyMergeFileDescriptorSets() below.
struct NamedFileDescriptorSet {
  const google::protobuf::FileDescriptorSet* absl_nonnull file_descriptor_set;

  // A human-readable name for the set. Used in error messages and in
  // 'merged_types', 'omitted_types' and 'omitted_extensions' of the result.
  std::string_view name;
};

// Result of PartiallyMergeFileDescriptorSets() below.
struct PartiallyMergeFileDescriptorSetsResult {
  struct MergedTypeInfo {
    // The name of the file which defines the type.
    std::string file_name;

    // The names of all inputs which define the type, in input order.
    std::vector<std::string> source_names;
  };

  // Information about an omitted type or extension.
  struct OmittedSymbolInfo {
    // Explains why the symbol has been omitted.
    intrinsic_proto::status::ExtendedStatus status;

    // The names of all inputs which define the symbol, in input order.
    std::vector<std::string> source_names;
  };

  // The merged file descriptor set. Contains all descriptors which have
  // compatible definitions across all inputs.
  google::protobuf::FileDescriptorSet merged_set;

  // Maps the full names of all message and enum types in 'merged_set' (except
  // for map entry messages) to information about the type.
  absl::btree_map<std::string, MergedTypeInfo> merged_types;

  // Maps the full names of all message and enum types which have been omitted
  // from 'merged_set' to information about the type.
  absl::btree_map<std::string, OmittedSymbolInfo> omitted_types;

  // Maps the full names of all extensions which have been omitted from
  // 'merged_set' to information about the extension.
  absl::btree_map<std::string, OmittedSymbolInfo> omitted_extensions;
};

// Merges the given file descriptor sets into a single, partial file descriptor
// set which contains merged descriptors for all descriptors which have
// compatible definitions in the inputs.
//
// If a descriptor is contained in more than one input, a corresponding merged
// descriptor will be included in the output. If a merged descriptor cannot be
// generated because the corresponding input descriptors are incompatible the
// descriptor itself and all other descriptors which depend on it will be
// omitted from the merged result.
//
// Merging example for a message type:
// - Input 1:       foo.proto: "message Foo { string foo = 1; }"
// - Input 2:       foo.proto: "message Foo { int64 bar = 2; }"
// - Merged Output: foo.proto: "message Foo { string foo = 1; int64 bar = 2; }"
//
// Some properties aren't merged (e.g., advanced options of enum values or
// declaration comments in SourceCodeInfo) and are taken from the first input
// which defines them. 'sets' should thus be ordered by preference, e.g., newest
// first.
//
// Requires that InitExtendedStatusSpecs() has been called with the specs from
// intrinsic_runtime/intrinsic/proto_tools/builder/extended_status_codes.h.
absl::StatusOr<PartiallyMergeFileDescriptorSetsResult>
PartiallyMergeFileDescriptorSets(absl::Span<const NamedFileDescriptorSet> sets);

}  // namespace intrinsic::executive

#endif  // INTRINSIC_PROTO_TOOLS_BUILDER_DESCRIPTOR_MERGE_H_
