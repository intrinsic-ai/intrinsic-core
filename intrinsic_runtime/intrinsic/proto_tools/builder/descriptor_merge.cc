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

#include "intrinsic_runtime/intrinsic/proto_tools/builder/descriptor_merge.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/base/nullability.h"
#include "absl/container/btree_map.h"
#include "absl/container/btree_set.h"
#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/functional/function_ref.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/strip.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/descriptor_database.h"
#include "google/protobuf/message.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "google/protobuf/text_format.h"
#include "intrinsic_runtime/intrinsic/proto_tools/builder/extended_status_codes.h"
#include "intrinsic/util/proto/descriptor_pools.h"
#include "intrinsic/util/proto/descriptor_proto_visitor.h"
#include "intrinsic/util/status/extended_status.pb.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/status/status_specs.h"

namespace intrinsic::executive {
namespace {

using ::google::protobuf::DescriptorPool;
using ::google::protobuf::DescriptorProto;
using ::google::protobuf::Edition;
using ::google::protobuf::EnumDescriptorProto;
using ::google::protobuf::EnumOptions;
using ::google::protobuf::EnumValueDescriptorProto;
using ::google::protobuf::EnumValueOptions;
using ::google::protobuf::FieldDescriptor;
using ::google::protobuf::FieldDescriptorProto;
using ::google::protobuf::FieldOptions;
using ::google::protobuf::FileDescriptorProto;
using ::google::protobuf::FileDescriptorSet;
using ::google::protobuf::FileOptions;
using ::google::protobuf::Message;
using ::google::protobuf::MessageOptions;
using ::google::protobuf::OneofDescriptorProto;
using ::google::protobuf::RepeatedPtrField;
using ::google::protobuf::SimpleDescriptorDatabase;
using ::google::protobuf::SourceCodeInfo;
using ::google::protobuf::TextFormat;
using ::intrinsic_proto::status::ExtendedStatus;
using MergedTypeInfo = PartiallyMergeFileDescriptorSetsResult::MergedTypeInfo;
using OmittedSymbolInfo =
    PartiallyMergeFileDescriptorSetsResult::OmittedSymbolInfo;

// These are not provided in any public Protobuf header.
constexpr std::string_view kSyntaxProto2 = "proto2";
constexpr std::string_view kSyntaxProto3 = "proto3";
constexpr std::string_view kSyntaxEditions = "editions";

struct FileWithSource {
  const FileDescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
};

struct EnumWithSource {
  const EnumDescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
};

struct EnumValueWithSource {
  const EnumValueDescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
};

// The enums which one input defines in a scope, i.e., the top-level enums of a
// file or the nested enums of a message.
struct EnumListWithSource {
  const RepeatedPtrField<EnumDescriptorProto>* absl_nonnull descriptors;
  std::string_view source_name;
};

struct MessageWithSource {
  const DescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
};

// The messages which one input defines in a scope, i.e., the top-level messages
// of a file or the nested messages of a message.
struct MessageListWithSource {
  const RepeatedPtrField<DescriptorProto>* absl_nonnull descriptors;
  std::string_view source_name;
};

struct FieldWithSource {
  const FieldDescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
  // The field's map entry message if it is a map field (see FindMapEntry()).
  const DescriptorProto* absl_nullable map_entry = nullptr;
  // The field's oneof if it is in one, including synthetic oneofs of proto3
  // optional fields (see FindOneof()).
  const OneofDescriptorProto* absl_nullable oneof = nullptr;
};

// The extensions which one input defines in a scope, i.e., the top-level
// extensions of a file or the nested extensions of a message.
struct ExtensionListWithSource {
  const RepeatedPtrField<FieldDescriptorProto>* absl_nonnull descriptors;
  std::string_view source_name;
};

struct OneofWithSource {
  const OneofDescriptorProto* absl_nonnull descriptor;
  std::string_view source_name;
};

// Problems found in the inputs, by the symbol (message, enum or extension) or
// file they belong to. Only contains problems with a symbol's or file's own
// definitions, never problems of its dependencies.
class Problems {
 public:
  void AddSymbolProblems(std::string_view symbol_name,
                         std::vector<ExtendedStatus> problems) {
    absl::c_move(problems,
                 std::back_inserter(problems_by_symbol_name_[symbol_name]));
  }

  void AddFileProblems(std::string_view file_name,
                       std::vector<ExtendedStatus> problems) {
    absl::c_move(problems,
                 std::back_inserter(problems_by_file_name_[file_name]));
  }

  bool IsEmpty() const {
    return problems_by_symbol_name_.empty() && problems_by_file_name_.empty();
  }

  absl::Span<const ExtendedStatus> GetSymbolProblems(
      std::string_view symbol_name) const {
    auto it = problems_by_symbol_name_.find(symbol_name);
    if (it == problems_by_symbol_name_.end()) {
      return {};
    }
    return it->second;
  }

  absl::Span<const ExtendedStatus> GetFileProblems(
      std::string_view file_name) const {
    auto it = problems_by_file_name_.find(file_name);
    if (it == problems_by_file_name_.end()) {
      return {};
    }
    return it->second;
  }

  // Returns a range of ExtendedStatus.
  auto GetAllProblems() const {
    return std::array{
               problems_by_symbol_name_ | std::views::values | std::views::join,
               problems_by_file_name_ | std::views::values | std::views::join} |
           std::views::join;
  }

 private:
  // Maps are sorted, e.g., for logging the problems in a meaningful order.
  absl::btree_map<std::string, std::vector<ExtendedStatus>>
      problems_by_symbol_name_;
  absl::btree_map<std::string, std::vector<ExtendedStatus>>
      problems_by_file_name_;
};

int64_t CountExtensionNumbers(const DescriptorProto& message) {
  int64_t count = 0;
  for (const DescriptorProto::ExtensionRange& range :
       message.extension_range()) {
    count += int64_t{range.end()} - range.start();
  }
  return count;
}

absl::Status CheckFileNameIsUnique(
    const FileDescriptorProto& file, std::string_view source_name,
    absl::flat_hash_set<std::string_view>& file_names_in_set) {
  if (file.name().empty()) {
    return absl::InvalidArgumentError(std::format(
        "File descriptor set '{}' contains a file with an empty name",
        source_name));
  }
  if (!file_names_in_set.insert(file.name()).second) {
    return absl::InvalidArgumentError(
        std::format("File '{}' is contained more than once in '{}'",
                    file.name(), source_name));
  }
  return absl::OkStatus();
}

// Result of GroupFilesByName() below.
struct InputFiles {
  // The names of all files in the order in which they are first encountered in
  // the inputs.
  std::vector<std::string_view> file_names_in_order;
  // All definitions of each file, in input order.
  absl::flat_hash_map<std::string_view, std::vector<FileWithSource>>
      files_by_name;
};

// Groups the input files. Fails if an input contains a file
// without a name or the same file more than once.
absl::StatusOr<InputFiles> GroupFilesByName(
    absl::Span<const NamedFileDescriptorSet> sets) {
  // Group all file descriptors by file name, keeping track of the order in
  // which file names are first encountered so that the output is deterministic.
  // If the input sets are all sorted topologically, the merged output set often
  // will be sorted topologically as well. This is the typical sorting in a file
  // descriptor set but is not absolutely required. For a guaranteed topological
  // sorting we'd need to explicitly sort the output set at the end.
  InputFiles inputs;
  for (const NamedFileDescriptorSet& set : sets) {
    absl::flat_hash_set<std::string_view> file_names_in_set;
    for (const FileDescriptorProto& file : set.file_descriptor_set->file()) {
      INTR_RETURN_IF_ERROR(
          CheckFileNameIsUnique(file, set.name, file_names_in_set));
      auto [it, inserted] = inputs.files_by_name.try_emplace(file.name());
      if (inserted) {
        inputs.file_names_in_order.push_back(file.name());
      }
      it->second.push_back({.descriptor = &file, .source_name = set.name});
    }
  }
  return inputs;
}

// Like CreateExtendedStatus() but always with severity ERROR (overrides any
// severity set in 'options').
ExtendedStatus CreateErrorExtendedStatus(
    uint32_t code, std::string_view user_message,
    const ExtendedStatusOptions& options = {}) {
  ExtendedStatusOptions error_options = options;
  error_options.severity = ExtendedStatus::ERROR;
  return CreateExtendedStatus(code, user_message, error_options);
}

// Joins, e.g., {"a", "b", "c"} to "a, b and c".
std::string JoinCommasAnd(absl::Span<const std::string> items) {
  if (items.size() <= 1) {
    return absl::StrJoin(items, "");
  }
  return std::format("{} and {}",
                     absl::StrJoin(items.first(items.size() - 1), ", "),
                     items.back());
}

// Joins, e.g., {"a", "b", "c"} to "a, b, c" and {"a", "b", "c", "d"} to
// "a, b, c, ...".
std::string JoinCommasEllipsis(absl::Span<const std::string_view> items) {
  constexpr size_t kMaxItems = 3;
  if (items.size() <= kMaxItems) {
    return absl::StrJoin(items, ", ");
  }
  return std::format("{}, ...", absl::StrJoin(items.first(kMaxItems), ", "));
}

// Describes which sources use which key, e.g., {"": {"fds_2"}, "pkg":
// {"fds_1", "fds_3"}} as "no package (fds_2) and package 'pkg' (fds_1, fds_3)"
// if 'describe_key' describes the keys as "no package" and "package 'pkg'".
template <typename Key, typename DescribeKey>
std::string DescribeSources(
    const absl::btree_map<Key, std::vector<std::string_view>>& sources_by_key,
    const DescribeKey& describe_key) {
  std::vector<std::string> descriptions;
  for (const auto& [key, sources] : sources_by_key) {
    descriptions.push_back(
        std::format("{} ({})", describe_key(key), JoinCommasEllipsis(sources)));
  }
  return JoinCommasAnd(descriptions);
}

// Joins, e.g., {"pkg", "Foo"} to "pkg.Foo", {"", "Foo"} to "Foo" and
// {"pkg.Foo", "Bar"} to "pkg.Foo.Bar".
std::string JoinFullName(std::string_view scope, std::string_view name) {
  return scope.empty() ? std::string(name) : std::format("{}.{}", scope, name);
}

// Describes the type of the field similar to .proto syntax, e.g., "int32",
// "repeated string", "pkg.Foo" or "map<string, pkg.Foo>". 'map_entry' must be
// the field's map entry message if it is a map field (see FindMapEntry()).
std::string DescribeFieldType(const FieldDescriptorProto& field,
                              const DescriptorProto* absl_nullable map_entry) {
  // Valid map entries have exactly two fields: key and value.
  if (map_entry != nullptr && map_entry->field_size() == 2) {
    return std::format(
        "map<{}, {}>",
        DescribeFieldType(map_entry->field(0), /*map_entry=*/nullptr),
        DescribeFieldType(map_entry->field(1), /*map_entry=*/nullptr));
  }
  // Message and enum types can be referenced by their full name with a leading
  // dot, e.g., ".pkg.Foo" or by a relative name without a leading dot. In
  // practice, all names generated by protoc have a leading dot.
  std::string type =
      field.has_type_name()
          ? std::string(absl::StripPrefix(field.type_name(), "."))
          : std::string(FieldDescriptor::TypeName(
                static_cast<FieldDescriptor::Type>(field.type())));
  // Note that LABEL_OPTIONAL is sort of the default value set by protoc in all
  // syntaxes/editions and, in particular, it is not related to field presence
  // and/or the 'optional' keyword in proto3. Thus it is not handled here.
  switch (field.label()) {
    case FieldDescriptorProto::LABEL_REPEATED:
      return std::format("repeated {}", type);
    case FieldDescriptorProto::LABEL_REQUIRED:
      return std::format("required {}", type);
    default:
      return type;
  }
}

// Returns the map entry message of 'field' if it is a map field and nullptr
// otherwise. 'message' must be the message which contains 'field' and
// 'full_name' its full name.
const DescriptorProto* absl_nullable FindMapEntry(
    const FieldDescriptorProto& field, const DescriptorProto& message,
    std::string_view full_name) {
  // Map fields are always repeated fields with a message type.
  if (field.label() != FieldDescriptorProto::LABEL_REPEATED ||
      field.type_name().empty()) {
    return nullptr;
  }
  // The map entry of a map field is always nested in the message which
  // contains the map field.
  for (const DescriptorProto& nested_type : message.nested_type()) {
    if (nested_type.options().map_entry() &&
        absl::StripPrefix(field.type_name(), ".") ==
            JoinFullName(full_name, nested_type.name())) {
      return &nested_type;
    }
  }
  return nullptr;
}

// Returns the oneof of 'field' if it has one (real or synthetic). 'message'
// must be the message which contains 'field'.
const OneofDescriptorProto* absl_nullable FindOneof(
    const FieldDescriptorProto& field, const DescriptorProto& message) {
  if (!field.has_oneof_index() || field.oneof_index() < 0 ||
      field.oneof_index() >= message.oneof_decl_size()) {
    return nullptr;
  }
  return &message.oneof_decl(field.oneof_index());
}

std::optional<std::string_view> GetRealOneofName(const FieldWithSource& field) {
  if (field.oneof == nullptr || field.descriptor->proto3_optional()) {
    return std::nullopt;
  }
  return field.oneof->name();
}

// Result of GroupFields() below.
struct InputFields {
  // For each input message definition the names of the fields in declaration
  // order.
  std::vector<std::vector<std::string_view>> field_names_by_input;
  // For each field name, all definitions of that field in input order.
  absl::btree_map<std::string_view, std::vector<FieldWithSource>>
      fields_by_name;
  // For each field number, all definitions of that field in input order.
  absl::btree_map<int32_t, std::vector<FieldWithSource>> fields_by_number;

  // The oneof name for each field which is in a real oneof (only useful after
  // checking that all inputs agree on this).
  absl::flat_hash_map<std::string_view, std::string_view>
      real_oneof_names_by_field_name;
  // For each real oneof name, all definitions of that oneof in input order.
  absl::btree_map<std::string_view, std::vector<OneofWithSource>>
      real_oneofs_by_name;
};

// Collects and groups the fields and oneofs of all definitions of a message.
InputFields GroupFields(const std::vector<MessageWithSource>& messages,
                        const std::string& full_name) {
  InputFields result;
  for (const MessageWithSource& message : messages) {
    std::vector<std::string_view>& field_names =
        result.field_names_by_input.emplace_back();
    for (const FieldDescriptorProto& field : message.descriptor->field()) {
      const FieldWithSource field_with_source = {
          .descriptor = &field,
          .source_name = message.source_name,
          .map_entry = FindMapEntry(field, *message.descriptor, full_name),
          .oneof = FindOneof(field, *message.descriptor)};
      field_names.push_back(field.name());
      result.fields_by_name[field.name()].push_back(field_with_source);
      result.fields_by_number[field.number()].push_back(field_with_source);
      if (std::optional<std::string_view> oneof_name =
              GetRealOneofName(field_with_source)) {
        result.real_oneof_names_by_field_name.try_emplace(field.name(),
                                                          *oneof_name);
        std::vector<OneofWithSource>& oneofs =
            result.real_oneofs_by_name[*oneof_name];
        // A oneof is reached once for each of its fields. Since inputs are
        // processed one by one, it is enough to check the last added definition
        // to prevent collecting duplicates.
        if (oneofs.empty() ||
            oneofs.back().descriptor != field_with_source.oneof) {
          oneofs.push_back({.descriptor = field_with_source.oneof,
                            .source_name = message.source_name});
        }
      }
    }
  }
  return result;
}

// Returns the set union of all given lists, assuming that the input lists are
// ordered sets (no repeating elements).
//
// The ordering of the output is deterministic but otherwise has no guaranteed
// property. This function heuristically tries to preserve the order of the
// names in each list, e.g., it returns ["a", "b", "c", "d"] for
// {["a", "b", "c"], ["a", "c", "d"]}. The heuristic is optimized for the
// assumption that the input lists are different versions of the same list,
// i.e., were created by modifying an initial list (by adding / removing /
// reordering elements). The input lists are not assumed to be given in any
// particular order.
std::vector<std::string_view> OrderedUnion(
    const std::vector<std::vector<std::string_view>>& lists) {
  if (lists.empty()) {
    return {};
  }

  // Sort input lists from longest to shortest.
  std::vector<absl::Span<const std::string_view>> lists_by_size(lists.begin(),
                                                                lists.end());
  absl::c_stable_sort(lists_by_size, [](absl::Span<const std::string_view> a,
                                        absl::Span<const std::string_view> b) {
    return a.size() > b.size();
  });

  // Start with a copy of the longest list to form the backbone of the result.
  std::vector<std::string_view> result(lists_by_size.front().begin(),
                                       lists_by_size.front().end());
  absl::flat_hash_set<std::string_view> result_set(result.begin(),
                                                   result.end());

  // Merge other lists into result (from second longest list to shortest one).
  for (absl::Span<const std::string_view> list :
       lists_by_size | std::views::drop(1)) {
    for (size_t i = 0; i < list.size(); ++i) {
      if (result_set.contains(list[i])) {
        continue;
      }
      auto position = result.end();
      if (i == 0) {
        // Insert list[0] right before the first list[j] (j > 0) that is already
        // in result, or at the end of result if there is none.
        absl::Span<const std::string_view> successors = list.subspan(1);
        if (auto successor = absl::c_find_if(successors,
                                             [&](std::string_view name) {
                                               return result_set.contains(name);
                                             });
            successor != successors.end()) {
          position = absl::c_find(result, *successor);
        }
      } else {
        // list[i-1] has been handled already and is guaranteed to be in
        // result. Insert list[i] right after list[i-1] in result.
        position = absl::c_find(result, list[i - 1]) + 1;
      }
      result.insert(position, list[i]);
      result_set.insert(list[i]);
    }
  }
  return result;
}

// Like OrderedUnion() for the field names of all definitions of a message, but
// keeps the fields of each real oneof consecutive (as required by
// DescriptorPool).
std::vector<std::string_view> OrderedUnionOfFieldNames(
    const InputFields& fields) {
  const std::vector<std::string_view> field_names =
      OrderedUnion(fields.field_names_by_input);

  // Post-process the result of OrderedUnion() by moving all field names
  // belonging to the same real oneof right after the first one. For this,
  // assign a sorting key based on index in 'field_names' (for non-oneof fields)
  // and first index of oneof (for oneof fields).
  //
  // Example:
  //   Index in 'field_names' | Field name(Oneof name) | Sort key
  //   0  |  A(a)  |  0 (first index of a)
  //   1  |  B(-)  |  1 (index of B)
  //   2  |  C(b)  |  2 (first index of b)
  //   3  |  D(a)  |  0 (first index of a)
  //   4  |  E(-)  |  4 (index of E)
  //   5  |  F(b)  |  2 (first index of b)
  //
  //   Output after sorting: A(a), D(a), B(-), C(b), F(b), E(-)
  std::vector<std::pair<size_t, std::string_view>> keys_and_field_names;
  keys_and_field_names.reserve(field_names.size());
  absl::flat_hash_map<std::string_view, size_t> first_index_by_oneof_name;
  for (size_t i = 0; i < field_names.size(); i++) {
    size_t key = i;
    if (auto it = fields.real_oneof_names_by_field_name.find(field_names[i]);
        it != fields.real_oneof_names_by_field_name.end()) {
      std::string_view oneof_name = it->second;
      first_index_by_oneof_name.try_emplace(oneof_name, i);
      key = first_index_by_oneof_name.at(oneof_name);
    }
    keys_and_field_names.emplace_back(key, field_names[i]);
  }
  // Sort by the keys we just defined.
  absl::c_stable_sort(keys_and_field_names, [](const auto& a, const auto& b) {
    return a.first < b.first;
  });

  std::vector<std::string_view> result;
  result.reserve(keys_and_field_names.size());
  for (const auto& [_, field_name] : keys_and_field_names) {
    result.push_back(field_name);
  }
  return result;
}

// Returns the JSON name of the field or, if it isn't set explicitly, the
// default JSON name. Protoc always sets this explicitly but other sources
// don't.
std::string GetEffectiveJsonName(const FieldWithSource& field) {
  if (field.descriptor->has_json_name()) {
    return field.descriptor->json_name();
  }

  // Derive the default JSON name in the same way as Protobuf, e.g., "foo_bar"
  // becomes "fooBar". This is copied from the internal Protobuf implementation
  // because we cannot easily access it. We'd need to go through, e.g.,
  // FieldDescriptor::json_name() which would require creating a DescriptorPool
  // just for this purpose. See
  // https://github.com/protocolbuffers/protobuf/blob/6cccd5ba056872922b389df20f7c30559a8815df/src/google/protobuf/naming_style.cc#L136.
  std::string json_name;
  json_name.reserve(field.descriptor->name().size());
  bool capitalize_next = false;
  for (char character : field.descriptor->name()) {
    if (character == '_') {
      capitalize_next = true;
    } else if (capitalize_next) {
      json_name.push_back(absl::ascii_toupper(character));
      capitalize_next = false;
    } else {
      json_name.push_back(character);
    }
  }
  return json_name;
}

// Maps the file's 'syntax' and 'edition' properties to the Edition enum. The
// values of this enum represent both syntax and edition in one value and are
// guaranteed to be "time-ordered".
absl::StatusOr<Edition> GetEffectiveEdition(const FileWithSource& source_file) {
  const FileDescriptorProto& file = *source_file.descriptor;

  // An empty syntax means "proto2".
  if (file.syntax().empty() || file.syntax() == kSyntaxProto2 ||
      file.syntax() == kSyntaxProto3) {
    if (file.has_edition()) {
      return absl::InvalidArgumentError(std::format(
          "File '{}' in '{}' has syntax '{}' but also sets edition '{}' "
          "(edition must only be set for syntax '{}')",
          file.name(), source_file.source_name, file.syntax(),
          google::protobuf::Edition_Name(file.edition()), kSyntaxEditions));
    }
    return file.syntax() == kSyntaxProto3 ? google::protobuf::EDITION_PROTO3
                                          : google::protobuf::EDITION_PROTO2;
  }
  if (file.syntax() == kSyntaxEditions) {
    if (!file.has_edition() ||
        file.edition() < google::protobuf::EDITION_2023) {
      return absl::InvalidArgumentError(std::format(
          "File '{}' in '{}' has syntax '{}' but no valid edition (got '{}', "
          "expected EDITION_2023 or later)",
          file.name(), source_file.source_name, kSyntaxEditions,
          file.has_edition() ? google::protobuf::Edition_Name(file.edition())
                             : "<unset>"));
    }
    return file.edition();
  }
  return absl::InvalidArgumentError(std::format(
      "File '{}' in '{}' has unsupported syntax '{}' (only '{}', '{}' and '{}' "
      "are supported)",
      file.name(), source_file.source_name, file.syntax(), kSyntaxProto2,
      kSyntaxProto3, kSyntaxEditions));
}

// Describes the edition similar to .proto syntax, e.g., "syntax 'proto3'" or
// "edition 2023".
std::string DescribeEdition(Edition edition) {
  switch (edition) {
    case google::protobuf::EDITION_PROTO2:
      return std::format("syntax '{}'", kSyntaxProto2);
    case google::protobuf::EDITION_PROTO3:
      return std::format("syntax '{}'", kSyntaxProto3);
    default:
      return std::format(
          "edition {}",
          absl::StripPrefix(google::protobuf::Edition_Name(edition),
                            "EDITION_"));
  }
}

std::string ToSingleLineTextproto(const Message& message) {
  if (message.ByteSizeLong() == 0) {
    return "";
  }
  TextFormat::Printer printer;
  printer.SetSingleLineMode(true);
  std::string text;
  printer.PrintToString(message, &text);
  // Single-line mode leaves a trailing space behind.
  return std::string(absl::StripTrailingAsciiWhitespace(text));
}

template <typename ItemWithSource>
std::string GetOptionsFeatures(const ItemWithSource& item) {
  return ToSingleLineTextproto(item.descriptor->options().features());
}

std::string DescribeOptionsFeatures(const std::string& features) {
  return features.empty() ? std::string("no features")
                          : std::format("features '{}'", features);
}

// Selects the full names which CollectNamesFromFile() collect.
struct CollectNamesOptions {
  // The names of all message and enum types. Map entry messages are excluded
  // since they are generated by protoc and not relevant to users.
  bool type_names = false;
  // The names of all extensions.
  bool extension_names = false;
  // The names of all message and enum types which are used by fields and
  // extensions. For map fields, this is the value type and not the map entry
  // message.
  bool used_type_names = false;
};

// Returns the full names selected by 'options' which are defined or used in the
// given file (including all nested messages).
absl::flat_hash_set<std::string> CollectNamesFromFile(
    const FileDescriptorProto& file, const CollectNamesOptions& options) {
  absl::flat_hash_set<std::string> names;
  const auto insert_type_name = [&](std::string_view type_name) {
    names.insert(std::string(absl::StripPrefix(type_name, ".")));
  };
  VisitFileDescriptorProto(
      file,
      {
          .on_message =
              [&](const MessageVisitContext& ctx,
                  const DescriptorProto& message) {
                if (options.type_names && !message.options().map_entry()) {
                  names.emplace(ctx.full_name);
                }
              },
          .on_field =
              [&](const FieldVisitContext& ctx,
                  const FieldDescriptorProto& field) {
                // Skip the map entry types of map fields.
                if (options.used_type_names && field.has_type_name() &&
                    FindMapEntry(field, *ctx.parent_message, ctx.scope) ==
                        nullptr) {
                  insert_type_name(field.type_name());
                }
              },
          .on_enum =
              [&](const EnumVisitContext& ctx, const EnumDescriptorProto&) {
                if (options.type_names) {
                  names.emplace(ctx.full_name);
                }
              },
          .on_extension =
              [&](const ExtensionVisitContext& ctx,
                  const FieldDescriptorProto& extension) {
                if (options.extension_names) {
                  names.emplace(ctx.full_name);
                }
                if (options.used_type_names) {
                  insert_type_name(extension.extendee());
                  if (extension.has_type_name()) {
                    insert_type_name(extension.type_name());
                  }
                }
              },
      });
  return names;
}

// Parameters of CheckPropertyEqualForAllItems() which are usually shared by
// multiple checks of the same items.
template <typename ItemWithSource>
struct PropertyCheckOptions {
  // The definitions to check, e.g., all definitions of the same field.
  // 'ItemWithSource' must have a 'source_name' member.
  absl::Span<const ItemWithSource> items;
  // The beginning of the message of a reported problem, e.g., "Message
  // 'pkg.Foo' has field 'bar' with ".
  std::string problem_intro;
  // Reported problems are appended to this list.
  std::vector<ExtendedStatus>& problems;
};

// Unwraps absl::StatusOr<T> to T. Leaves other types as they are.
template <typename T>
struct UnwrapIfStatusOr {
  using type = T;
};
template <typename T>
struct UnwrapIfStatusOr<absl::StatusOr<T>> {
  using type = T;
};

// Appends a problem with the given code to 'PropertyCheckOptions.problems' if
// 'get_property' doesn't return the same value for all items. 'get_property'
// may return an absl::StatusOr, in which case this fails if 'get_property'
// fails for any item.
template <typename ItemWithSource, typename GetProperty,
          typename DescribeProperty>
absl::Status CheckPropertyEqualForAllItems(
    const PropertyCheckOptions<ItemWithSource>& options, uint32_t code,
    GetProperty get_property, DescribeProperty describe_property) {
  using Property = typename UnwrapIfStatusOr<std::decay_t<
      std::invoke_result_t<GetProperty&, const ItemWithSource&>>>::type;
  absl::btree_map<Property, std::vector<std::string_view>> sources_by_property;
  for (const ItemWithSource& item : options.items) {
    // Wrapping is a no-op if 'get_property' already returns an absl::StatusOr.
    INTR_ASSIGN_OR_RETURN(Property property,
                          absl::StatusOr<Property>(get_property(item)));
    sources_by_property[std::move(property)].push_back(item.source_name);
  }
  if (sources_by_property.size() > 1) {
    options.problems.push_back(CreateErrorExtendedStatus(
        code,
        absl::StrCat(options.problem_intro,
                     DescribeSources(sources_by_property, describe_property),
                     ".")));
  }
  return absl::OkStatus();
}

// Sets the given boolean fields of 'merged.options()' (e.g.
// EnumDescriptorProto.options) to true if any of the 'definitions' (e.g.,
// EnumWithSource items) sets them. 'option_numbers' are field numbers of the
// options message (e.g., EnumOptions::kDeprecatedFieldNumber).
template <typename ItemsWithSource, typename MergedProto>
void SetBoolOptionsIfSetByAnyDefinition(const ItemsWithSource& definitions,
                                        absl::Span<const int> option_numbers,
                                        MergedProto& merged) {
  for (int number : option_numbers) {
    const FieldDescriptor* option_field =
        merged.options().GetDescriptor()->FindFieldByNumber(number);
    if (absl::c_any_of(definitions, [&](const auto& definition) {
          const Message& options = definition.descriptor->options();
          return options.GetReflection()->GetBool(options, option_field);
        })) {
      Message* merged_options = merged.mutable_options();
      merged_options->GetReflection()->SetBool(merged_options, option_field,
                                               true);
    }
  }
}

EnumValueDescriptorProto MergeCompatibleEnumValues(
    absl::Span<const EnumValueWithSource> values) {
  EnumValueDescriptorProto merged = *values.front().descriptor;
  // Mark the value as deprecated and/or sensitive if any definition does. All
  // other options are taken from the first definition.
  SetBoolOptionsIfSetByAnyDefinition(
      values,
      {EnumValueOptions::kDeprecatedFieldNumber,
       EnumValueOptions::kDebugRedactFieldNumber},
      merged);
  return merged;
}

// Merges one or more enum descriptors of the same enum. Assumes all given enums
// have the same name and full name.
absl::StatusOr<std::optional<EnumDescriptorProto>> MergeEnums(
    const std::vector<EnumWithSource>& enums, const std::string& full_name,
    Problems& problems) {
  std::vector<const EnumValueDescriptorProto*> merged_values;
  absl::btree_map<std::string_view, std::vector<EnumValueWithSource>>
      values_by_name;
  absl::btree_map<int32_t, std::vector<EnumValueWithSource>>
      first_values_by_number;
  absl::btree_map<int32_t, std::vector<std::string_view>>
      sources_by_default_number;
  for (const EnumWithSource& enum_with_source : enums) {
    // The first value is the default value.
    if (!enum_with_source.descriptor->value().empty()) {
      sources_by_default_number[enum_with_source.descriptor->value(0).number()]
          .push_back(enum_with_source.source_name);
    }
    absl::flat_hash_set<int32_t> numbers;
    for (const EnumValueDescriptorProto& value :
         enum_with_source.descriptor->value()) {
      const EnumValueWithSource value_with_source = {
          .descriptor = &value, .source_name = enum_with_source.source_name};
      std::vector<EnumValueWithSource>& values = values_by_name[value.name()];
      // In compatible definitions, values with the same name and number only
      // differ in their options, which are merged below.
      if (values.empty()) {
        merged_values.push_back(&value);
      }
      values.push_back(value_with_source);
      // Only the first value with a given number is relevant for the name
      // collision check (it's the one used, e.g., for JSON). Further values
      // with the same number are aliases and can all be added to the merged
      // enum.
      if (numbers.insert(value.number()).second) {
        first_values_by_number[value.number()].push_back(value_with_source);
      }
    }
  }

  std::vector<ExtendedStatus> enum_problems;
  if (sources_by_default_number.size() > 1) {
    // Inputs must all have the same default value. It's usually zero, but
    // proto2 does allow non-zero enum default values.
    enum_problems.push_back(CreateErrorExtendedStatus(
        kEnumDefaultValuesNotEqual,
        std::format(
            "Enum '{}' has {}.", full_name,
            DescribeSources(sources_by_default_number, [](int32_t number) {
              return std::format("default value {}", number);
            }))));
  }
  for (const auto& [name, values] : values_by_name) {
    const PropertyCheckOptions<EnumValueWithSource> options = {
        .items = values,
        .problem_intro =
            std::format("Enum '{}' has value '{}' with ", full_name, name),
        .problems = enum_problems};
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kEnumValueNumbersNotEqual,
        /*get_property=*/
        [](const EnumValueWithSource& value) {
          return value.descriptor->number();
        },
        /*describe_property=*/
        [](int32_t number) { return std::format("number {}", number); }));
  }
  for (const auto& [number, values] : first_values_by_number) {
    const PropertyCheckOptions<EnumValueWithSource> options = {
        .items = values,
        .problem_intro =
            std::format("Enum '{}' has number {} with ", full_name, number),
        .problems = enum_problems};
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kEnumValueNamesNotEqual,
        /*get_property=*/
        [](const EnumValueWithSource& value) -> std::string_view {
          return value.descriptor->name();
        },
        /*describe_property=*/
        [](std::string_view name) { return std::format("name '{}'", name); }));
  }
  // Like syntax and edition, features influence how an enum must be
  // interpreted, e.g., whether it is open or closed.
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      PropertyCheckOptions<EnumWithSource>{
          .items = enums,
          .problem_intro = std::format("Enum '{}' has ", full_name),
          .problems = enum_problems},
      kEnumFeaturesNotEqual, GetOptionsFeatures<EnumWithSource>,
      DescribeOptionsFeatures));
  if (!enum_problems.empty()) {
    problems.AddSymbolProblems(full_name, std::move(enum_problems));
    return std::nullopt;
  }

  // Sort the values by number, keeping the first value (the enum's default
  // value) in place.
  if (!merged_values.empty()) {
    std::stable_sort(merged_values.begin() + 1, merged_values.end(),
                     [](const EnumValueDescriptorProto* value_a,
                        const EnumValueDescriptorProto* value_b) {
                       return value_a->number() < value_b->number();
                     });
  }

  EnumDescriptorProto merged = *enums.front().descriptor;

  merged.clear_value();
  for (const EnumValueDescriptorProto* value : merged_values) {
    *merged.add_value() =
        MergeCompatibleEnumValues(values_by_name.at(value->name()));
  }

  // Merge enum options: If any input enum has allow_alias / deprecated /
  // deprecated_legacy_json_field_conflicts, the merged enum needs to have it as
  // well. Keep all other option values from the first input.
  SetBoolOptionsIfSetByAnyDefinition(
      enums,
      {EnumOptions::kAllowAliasFieldNumber, EnumOptions::kDeprecatedFieldNumber,
       EnumOptions::kDeprecatedLegacyJsonFieldConflictsFieldNumber},
      merged);

  // Drop reserved ranges and names. They only prevent reusing numbers and names
  // in .proto files so we don't need them in the output. Not clearing them can
  // result in an invalid enum, e.g., if another definition still has a value
  // with a number which the first one reserves.
  merged.clear_reserved_range();
  merged.clear_reserved_name();

  // 'visibility': Keep the visibility of the first definition. Only relevant
  // for protoc but not for loading a descriptor pool, so it's OK for the merged
  // value to be "incorrect".

  return merged;
}

// Merges the enums of all given lists by name and returns the merged enums.
// Each list contains the enums which one input defines in 'scope'. This is
// either a package (for top-level enums) or the full name of a message (for
// nested enums).
absl::StatusOr<RepeatedPtrField<EnumDescriptorProto>> MergeEnumLists(
    const std::vector<EnumListWithSource>& enum_lists, const std::string& scope,
    Problems& problems) {
  // Collect all enums in the input lists.
  std::vector<std::vector<std::string_view>> enum_names_by_list;
  absl::flat_hash_map<std::string_view, std::vector<EnumWithSource>>
      enums_by_name;
  for (const EnumListWithSource& enum_list : enum_lists) {
    std::vector<std::string_view>& enum_names =
        enum_names_by_list.emplace_back();
    for (const EnumDescriptorProto& enum_type : *enum_list.descriptors) {
      enum_names.push_back(enum_type.name());
      enums_by_name[enum_type.name()].push_back(
          {.descriptor = &enum_type, .source_name = enum_list.source_name});
    }
  }

  // For each enum name: Create merged enum and append.
  RepeatedPtrField<EnumDescriptorProto> merged_enums;
  for (std::string_view enum_name : OrderedUnion(enum_names_by_list)) {
    const std::vector<EnumWithSource>& enums = enums_by_name.at(enum_name);
    std::string full_name =
        JoinFullName(scope, enums.front().descriptor->name());
    INTR_ASSIGN_OR_RETURN(std::optional<EnumDescriptorProto> merged_enum,
                          MergeEnums(enums, full_name, problems));
    if (merged_enum.has_value()) {
      *merged_enums.Add() = *std::move(merged_enum);
    }
  }
  return merged_enums;
}

// Checks that all definitions of the same field or extension are compatible.
// Note that some checks can never trigger for extensions (e.g., extensions
// cannot be in a oneof).
absl::Status CheckFieldOrExtensionDefinitionsAreCompatible(
    absl::Span<const FieldWithSource> fields, std::string problem_intro,
    std::vector<ExtendedStatus>& problems) {
  const PropertyCheckOptions<FieldWithSource> options = {
      .items = fields,
      .problem_intro = std::move(problem_intro),
      .problems = problems};
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldNumbersNotEqual,
      /*get_property=*/
      [](const FieldWithSource& field) { return field.descriptor->number(); },
      /*describe_property=*/
      [](int32_t number) { return std::format("number {}", number); }));
  // This covers 'FieldDescriptorProto.type', '.type_name' and '.label' as
  // well as the key and value types of map fields.
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldTypesNotEqual,
      /*get_property=*/
      [](const FieldWithSource& field) {
        return DescribeFieldType(*field.descriptor, field.map_entry);
      },
      /*describe_property=*/
      [](const std::string& type) { return std::format("type '{}'", type); }));
  // This covers 'FieldDescriptorProto.json_name'. We currently don't check
  // for other "JSON problems", e.g., in proto3 all field names in a message
  // must have a different *default* JSON name (not *effective* JSON name).
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldJsonNamesNotEqual, GetEffectiveJsonName,
      /*describe_property=*/
      [](const std::string& json_name) {
        return std::format("JSON name '{}'", json_name);
      }));
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldDefaultValuesNotEqual,
      /*get_property=*/
      [](const FieldWithSource& field) -> std::optional<std::string_view> {
        if (!field.descriptor->has_default_value()) {
          return std::nullopt;
        }
        return field.descriptor->default_value();
      },
      /*describe_property=*/
      [](std::optional<std::string_view> default_value) {
        return default_value.has_value()
                   ? std::format("default value '{}'", *default_value)
                   : std::string("no default value");
      }));
  // 'FieldDescriptorProto.proto3_optional' has no effect on message fields and
  // extensions since they always have explicit presence. If all definitions
  // are message fields or extensions we can thus skip this check (and it
  // doesn't matter what we use for the merged descriptor). If some definitions
  // are message fields and some are not, the type check above already reports
  // a problem and we also skip to avoid weird errors.
  if (absl::c_none_of(fields, [](const FieldWithSource& field) {
        return field.descriptor->type() == FieldDescriptorProto::TYPE_MESSAGE ||
               field.descriptor->has_extendee();
      })) {
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kFieldPresencesNotEqual,
        /*get_property=*/
        [](const FieldWithSource& field) {
          return field.descriptor->proto3_optional();
        },
        /*describe_property=*/
        [](bool proto3_optional) {
          return proto3_optional ? "proto3 optional" : "no proto3 optional";
        }));
  }
  // Don't allow moving a field into or out of a oneof. This changes field
  // semantics and it's also not obvious how to merge that. Synthetic oneofs
  // can be ignored here, they are covered by the presence check above.
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldOneofsNotEqual, GetRealOneofName,
      /*describe_property=*/
      [](std::optional<std::string_view> oneof_name) {
        return oneof_name.has_value() ? std::format("oneof '{}'", *oneof_name)
                                      : std::string("no oneof");
      }));
  // Field features influence how a field must be interpreted, e.g., whether
  // it has explicit presence or how it is encoded on the wire.
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      options, kFieldFeaturesNotEqual, GetOptionsFeatures<FieldWithSource>,
      DescribeOptionsFeatures));
  return absl::OkStatus();
}

FieldDescriptorProto MergeCompatibleFieldsOrExtensions(
    absl::Span<const FieldWithSource> fields) {
  FieldDescriptorProto merged = *fields.front().descriptor;
  // Mark the field as deprecated and/or sensitive if any definition does. All
  // other options are taken from the first definition.
  SetBoolOptionsIfSetByAnyDefinition(fields,
                                     {FieldOptions::kDeprecatedFieldNumber,
                                      FieldOptions::kDebugRedactFieldNumber},
                                     merged);
  return merged;
}

// Result of MergeCompatibleFieldsAndOneofs() below.
struct MergedFieldsAndOneofs {
  RepeatedPtrField<FieldDescriptorProto> fields;
  RepeatedPtrField<OneofDescriptorProto> oneofs;
};

MergedFieldsAndOneofs MergeCompatibleFieldsAndOneofs(
    const InputFields& input_fields) {
  MergedFieldsAndOneofs result;

  // Add all fields and real oneofs.
  absl::flat_hash_map<std::string_view, int32_t> indices_by_oneof_name;
  for (std::string_view name : OrderedUnionOfFieldNames(input_fields)) {
    FieldDescriptorProto& merged_field = *result.fields.Add();
    merged_field =
        MergeCompatibleFieldsOrExtensions(input_fields.fields_by_name.at(name));
    merged_field.clear_oneof_index();
    if (auto it = input_fields.real_oneof_names_by_field_name.find(name);
        it != input_fields.real_oneof_names_by_field_name.end()) {
      std::string_view oneof_name = it->second;
      auto [oneof_name_and_index, inserted] =
          indices_by_oneof_name.try_emplace(oneof_name, result.oneofs.size());
      if (inserted) {
        // Compatible definitions of a oneof can only differ in irrelevant parts
        // of their options. Simply take the first definition.
        *result.oneofs.Add() =
            *input_fields.real_oneofs_by_name.at(oneof_name).front().descriptor;
      }
      merged_field.set_oneof_index(oneof_name_and_index->second);
    }
  }

  // Add synthetic oneofs: DescriptorPool requires those to come after all other
  // oneofs.
  for (FieldDescriptorProto& merged_field : result.fields) {
    const FieldWithSource& first_field =
        input_fields.fields_by_name.at(merged_field.name()).front();
    if (first_field.oneof != nullptr &&
        first_field.descriptor->proto3_optional()) {
      merged_field.set_oneof_index(result.oneofs.size());
      *result.oneofs.Add() = *first_field.oneof;
    }
  }
  return result;
}

// Merges one or more definitions of the same extension. Returns std::nullopt if
// the definitions are incompatible.
absl::StatusOr<std::optional<FieldDescriptorProto>> MergeExtensions(
    absl::Span<const FieldWithSource> extensions, const std::string& full_name,
    Problems& problems) {
  std::vector<ExtendedStatus> extension_problems;
  const std::string problem_intro =
      std::format("Extension '{}' has ", full_name);
  INTR_RETURN_IF_ERROR(CheckFieldOrExtensionDefinitionsAreCompatible(
      extensions, problem_intro, extension_problems));
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      PropertyCheckOptions<FieldWithSource>{.items = extensions,
                                            .problem_intro = problem_intro,
                                            .problems = extension_problems},
      kExtensionExtendeesNotEqual,
      /*get_property=*/
      [](const FieldWithSource& extension) -> std::string_view {
        return absl::StripPrefix(extension.descriptor->extendee(), ".");
      },
      /*describe_property=*/
      [](std::string_view extendee) {
        return std::format("extendee '{}'", extendee);
      }));
  if (!extension_problems.empty()) {
    problems.AddSymbolProblems(full_name, std::move(extension_problems));
    return std::nullopt;
  }
  return MergeCompatibleFieldsOrExtensions(extensions);
}

// Merges the extensions of all given lists by name and returns the merged
// extensions. Each list contains the extensions which one input defines in
// 'scope'. This is either a package (for top-level extensions) or the full name
// of a message (for nested extensions).
absl::StatusOr<RepeatedPtrField<FieldDescriptorProto>> MergeExtensionLists(
    const std::vector<ExtensionListWithSource>& extension_lists,
    const std::string& scope, Problems& problems) {
  std::vector<std::vector<std::string_view>> extension_names_by_list;
  absl::flat_hash_map<std::string_view, std::vector<FieldWithSource>>
      extensions_by_name;
  for (const ExtensionListWithSource& extension_list : extension_lists) {
    std::vector<std::string_view>& extension_names =
        extension_names_by_list.emplace_back();
    for (const FieldDescriptorProto& extension : *extension_list.descriptors) {
      extension_names.push_back(extension.name());
      extensions_by_name[extension.name()].push_back(
          {.descriptor = &extension,
           .source_name = extension_list.source_name});
    }
  }

  RepeatedPtrField<FieldDescriptorProto> merged_extensions;
  for (std::string_view extension_name :
       OrderedUnion(extension_names_by_list)) {
    const std::vector<FieldWithSource>& extensions =
        extensions_by_name.at(extension_name);
    INTR_ASSIGN_OR_RETURN(
        std::optional<FieldDescriptorProto> merged_extension,
        MergeExtensions(
            extensions,
            JoinFullName(scope, extensions.front().descriptor->name()),
            problems));
    if (merged_extension.has_value()) {
      *merged_extensions.Add() = *std::move(merged_extension);
    }
  }
  return merged_extensions;
}

// No field number of the merged message may be contained in any of the
// extension ranges of any input definition. With the merged message descriptor
// we'd like to be able to deserialize messages created with any of the input
// descriptors, and such messages can carry extensions with any number from any
// of the extension ranges of any input definition which we don't want to be
// parsed into a regular field.
void CheckFieldNumbersAreNotInExtensionRanges(
    const std::vector<MessageWithSource>& messages,
    const InputFields& input_fields, const std::string& full_name,
    std::vector<ExtendedStatus>& problems) {
  for (const auto& [number, fields] : input_fields.fields_by_number) {
    std::vector<std::string_view> extension_range_sources;
    for (const MessageWithSource& message : messages) {
      if (absl::c_any_of(
              message.descriptor->extension_range(),
              [number](const DescriptorProto::ExtensionRange& range) {
                return range.start() <= number && number < range.end();
              })) {
        extension_range_sources.push_back(message.source_name);
      }
    }
    if (!extension_range_sources.empty()) {
      std::vector<std::string_view> field_sources;
      for (const FieldWithSource& field : fields) {
        field_sources.push_back(field.source_name);
      }
      problems.push_back(CreateErrorExtendedStatus(
          kMessageFieldInExtensionRange,
          std::format("Message '{}' uses number {} for field '{}' ({}) and for "
                      "extensions ({}).",
                      full_name, number, fields.front().descriptor->name(),
                      JoinCommasEllipsis(field_sources),
                      JoinCommasEllipsis(extension_range_sources))));
    }
  }
}

absl::StatusOr<RepeatedPtrField<DescriptorProto>> MergeMessageLists(
    const std::vector<MessageListWithSource>& message_lists,
    const std::string& scope, Problems& problems);

// Merges one or more message descriptors of the same message, including their
// nested messages and enums. Assumes all given messages have the same name and
// full name.
absl::StatusOr<std::optional<DescriptorProto>> MergeMessages(
    const std::vector<MessageWithSource>& messages,
    const std::string& full_name, Problems& problems) {
  const InputFields input_fields = GroupFields(messages, full_name);

  std::vector<ExtendedStatus> message_problems;
  for (const auto& [name, fields] : input_fields.fields_by_name) {
    INTR_RETURN_IF_ERROR(CheckFieldOrExtensionDefinitionsAreCompatible(
        fields,
        std::format("Message '{}' has field '{}' with ", full_name, name),
        message_problems));
  }
  for (const auto& [number, fields] : input_fields.fields_by_number) {
    const PropertyCheckOptions<FieldWithSource> options = {
        .items = fields,
        .problem_intro = std::format("Message '{}' has field number {} with ",
                                     full_name, number),
        .problems = message_problems};
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kMessageFieldNamesNotEqual,
        /*get_property=*/
        [](const FieldWithSource& field) -> std::string_view {
          return field.descriptor->name();
        },
        /*describe_property=*/
        [](std::string_view name) { return std::format("name '{}'", name); }));
  }
  CheckFieldNumbersAreNotInExtensionRanges(messages, input_fields, full_name,
                                           message_problems);
  // Fields inherit the message's features, so they influence how the fields
  // must be interpreted as well, e.g., whether they have explicit presence.
  INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
      PropertyCheckOptions<MessageWithSource>{
          .items = messages,
          .problem_intro = std::format("Message '{}' has ", full_name),
          .problems = message_problems},
      kMessageFeaturesNotEqual, GetOptionsFeatures<MessageWithSource>,
      DescribeOptionsFeatures));
  // The fields of a oneof inherit its features. Synthetic oneofs don't
  // need to be checked since they only exist in proto3, which has no features.
  for (const auto& [name, oneofs] : input_fields.real_oneofs_by_name) {
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        PropertyCheckOptions<OneofWithSource>{
            .items = oneofs,
            .problem_intro = std::format("Message '{}' has oneof '{}' with ",
                                         full_name, name),
            .problems = message_problems},
        kMessageOneofFeaturesNotEqual, GetOptionsFeatures<OneofWithSource>,
        DescribeOptionsFeatures));
  }

  // Merge the nested messages and enums even if this message has problems and
  // will be omitted (including nested types), so that the problems of the
  // nested types themselves get reported as well.
  std::vector<MessageListWithSource> nested_message_lists;
  std::vector<EnumListWithSource> nested_enum_lists;
  for (const MessageWithSource& message : messages) {
    nested_message_lists.push_back(
        {.descriptors = &message.descriptor->nested_type(),
         .source_name = message.source_name});
    nested_enum_lists.push_back(
        {.descriptors = &message.descriptor->enum_type(),
         .source_name = message.source_name});
  }
  INTR_ASSIGN_OR_RETURN(
      RepeatedPtrField<DescriptorProto> merged_nested_messages,
      MergeMessageLists(nested_message_lists, /*scope=*/full_name, problems));
  INTR_ASSIGN_OR_RETURN(
      RepeatedPtrField<EnumDescriptorProto> merged_nested_enums,
      MergeEnumLists(nested_enum_lists, /*scope=*/full_name, problems));

  if (!message_problems.empty()) {
    problems.AddSymbolProblems(full_name, std::move(message_problems));
    return std::nullopt;
  }

  DescriptorProto merged = *messages.front().descriptor;

  auto [merged_fields, merged_oneofs] =
      MergeCompatibleFieldsAndOneofs(input_fields);
  *merged.mutable_field() = std::move(merged_fields);
  *merged.mutable_oneof_decl() = std::move(merged_oneofs);

  std::vector<ExtensionListWithSource> extension_lists;
  for (const MessageWithSource& message : messages) {
    extension_lists.push_back({.descriptors = &message.descriptor->extension(),
                               .source_name = message.source_name});
  }
  INTR_ASSIGN_OR_RETURN(*merged.mutable_extension(),
                        MergeExtensionLists(extension_lists,
                                            /*scope=*/full_name, problems));

  *merged.mutable_nested_type() = std::move(merged_nested_messages);
  *merged.mutable_enum_type() = std::move(merged_nested_enums);

  // 'extension_range': Copy from the definition which contains the most
  // extension numbers. Assuming that ranges only get extended over time, this
  // is the newest definition. We don't do a full merge handling potentially
  // conflicting declarations and options. Extension ranges are not allowed in
  // proto3 files, so typically only relatively stable proto2 files from
  // google/protobuf such as descriptor.proto have extension ranges and this
  // simple approach is sufficient.
  const MessageWithSource& definition_with_most_extension_numbers =
      *std::ranges::max_element(
          messages, /*comp=*/{}, [](const MessageWithSource& message) {
            return CountExtensionNumbers(*message.descriptor);
          });
  *merged.mutable_extension_range() =
      definition_with_most_extension_numbers.descriptor->extension_range();

  // Merge message options: If any input message has deprecated /
  // deprecated_legacy_json_field_conflicts, the merged message needs to have it
  // as well, e.g., because it might contain fields with conflicting JSON names
  // from that input. Keep all other option values from the first input.
  SetBoolOptionsIfSetByAnyDefinition(
      messages,
      {MessageOptions::kDeprecatedFieldNumber,
       MessageOptions::kDeprecatedLegacyJsonFieldConflictsFieldNumber},
      merged);

  // Drop reserved ranges and names. They only prevent reusing numbers and names
  // in .proto files so we don't need them in the output. Not clearing them can
  // result in an invalid message, e.g., if another definition still has a
  // field with a number which the first one reserves.
  merged.clear_reserved_range();
  merged.clear_reserved_name();

  // 'visibility': Keep the visibility of the first definition. Only relevant
  // for protoc but not for loading a descriptor pool, so it's OK for the merged
  // value to be "incorrect".

  return merged;
}

// Merges the messages of all given lists by name and returns the merged
// messages. Each list contains the messages which one input defines in 'scope'.
// This is either a package (for top-level messages) or the full name of a
// message (for nested messages).
absl::StatusOr<RepeatedPtrField<DescriptorProto>> MergeMessageLists(
    const std::vector<MessageListWithSource>& message_lists,
    const std::string& scope, Problems& problems) {
  // Collect all messages in the input lists.
  std::vector<std::vector<std::string_view>> message_names_by_list;
  absl::flat_hash_map<std::string_view, std::vector<MessageWithSource>>
      messages_by_name;
  for (const MessageListWithSource& message_list : message_lists) {
    std::vector<std::string_view>& message_names =
        message_names_by_list.emplace_back();
    for (const DescriptorProto& message : *message_list.descriptors) {
      message_names.push_back(message.name());
      messages_by_name[message.name()].push_back(
          {.descriptor = &message, .source_name = message_list.source_name});
    }
  }

  // For each message name: Create merged message and append.
  RepeatedPtrField<DescriptorProto> merged_messages;
  for (std::string_view message_name : OrderedUnion(message_names_by_list)) {
    const std::vector<MessageWithSource>& messages =
        messages_by_name.at(message_name);
    // Map entry messages are generated by protoc for map fields. They don't
    // need to be merged because conflicts in their key and value types are
    // reported for the map fields (see DescribeFieldType()). This assumes that
    // we are not merging two messages with different map fields whose field
    // names map to the same map entry message name - this case is currently not
    // handled and can lead to an invalid merged message descriptor.
    if (messages.front().descriptor->options().map_entry()) {
      *merged_messages.Add() = *messages.front().descriptor;
      continue;
    }
    std::string full_name =
        JoinFullName(scope, messages.front().descriptor->name());
    INTR_ASSIGN_OR_RETURN(std::optional<DescriptorProto> merged_message,
                          MergeMessages(messages, full_name, problems));
    if (merged_message.has_value()) {
      *merged_messages.Add() = *std::move(merged_message);
    }
  }
  return merged_messages;
}

// Assumes that there is at least one file and that all files have the same
// name, package, syntax, edition, and file-level features.
absl::StatusOr<FileDescriptorProto> MergeCompatibleFiles(
    const std::vector<FileWithSource>& files, Problems& problems) {
  FileDescriptorProto merged;
  merged.set_name(files.front().descriptor->name());

  // Unset syntax and "proto2" are equivalent, keep what the first file has.
  if (files.front().descriptor->has_syntax()) {
    merged.set_syntax(files.front().descriptor->syntax());
  }
  if (files.front().descriptor->has_edition()) {
    merged.set_edition(files.front().descriptor->edition());
  }

  if (!files.front().descriptor->package().empty()) {
    merged.set_package(files.front().descriptor->package());
  }

  // 'dependency', 'public_dependency' and 'option_dependency': Not set here.
  // Imports are generated from scratch, IWYU-style at a later stage after all
  // unsupported types have been omitted (from this and other files).

  // Merge messages in file (including nested messages/enums).
  std::vector<MessageListWithSource> message_lists;
  for (const FileWithSource& file : files) {
    message_lists.push_back({.descriptors = &file.descriptor->message_type(),
                             .source_name = file.source_name});
  }
  INTR_ASSIGN_OR_RETURN(
      *merged.mutable_message_type(),
      MergeMessageLists(message_lists,
                        /*scope=*/files.front().descriptor->package(),
                        problems));

  // Merge top-level enums in file.
  std::vector<EnumListWithSource> enum_lists;
  for (const FileWithSource& file : files) {
    enum_lists.push_back({.descriptors = &file.descriptor->enum_type(),
                          .source_name = file.source_name});
  }
  INTR_ASSIGN_OR_RETURN(
      *merged.mutable_enum_type(),
      MergeEnumLists(enum_lists, /*scope=*/files.front().descriptor->package(),
                     problems));

  // Merge top-level extensions in file.
  std::vector<ExtensionListWithSource> extension_lists;
  for (const FileWithSource& file : files) {
    extension_lists.push_back({.descriptors = &file.descriptor->extension(),
                               .source_name = file.source_name});
  }
  INTR_ASSIGN_OR_RETURN(
      *merged.mutable_extension(),
      MergeExtensionLists(extension_lists,
                          /*scope=*/files.front().descriptor->package(),
                          problems));

  // Take the file options from the first definition, except for:
  //  - 'optimize_for': Drop. It only matters for code generators, but
  //    descriptor pools reject non-lite files which import lite files. Such
  //    imports could be generated if the inputs disagree whether a file is
  //    lite.
  //  - 'deprecated': Set it if any definition does.
  FileOptions options = files.front().descriptor->options();
  options.clear_optimize_for();
  if (options.ByteSizeLong() > 0) {
    *merged.mutable_options() = std::move(options);
  }
  SetBoolOptionsIfSetByAnyDefinition(
      files, {FileOptions::kDeprecatedFieldNumber}, merged);

  return merged;
}

// Merges all definitions of each input file and adds the problems found to
// 'problems'. Files with incompatible definitions are left out, as are
// incompatible types in the merged files. The result may still contain types
// which depend on omitted types.
absl::StatusOr<FileDescriptorSet> MergeAllFiles(const InputFiles& inputs,
                                                Problems& problems) {
  FileDescriptorSet merged_set;
  for (std::string_view file_name : inputs.file_names_in_order) {
    const std::vector<FileWithSource>& files =
        inputs.files_by_name.at(file_name);
    // Files with incompatibilities are not merged. All their types are omitted
    // instead.
    std::vector<ExtendedStatus> file_problems;
    const PropertyCheckOptions<FileWithSource> options = {
        .items = files,
        .problem_intro = std::format("File '{}' has ", file_name),
        .problems = file_problems};
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kFilePackagesNotEqual,
        /*get_property=*/
        [](const FileWithSource& file) -> std::string_view {
          return file.descriptor->package();
        },
        /*describe_property=*/
        [](std::string_view package) {
          return package.empty() ? std::string("no package")
                                 : std::format("package '{}'", package);
        }));
    // Syntax/edition affect how descriptor protos have to be interpreted (e.g.
    // how field presence on/off is represented in a FieldDescriptorProto). We
    // thus cannot easily support merging descriptors with different
    // syntax/edition versions. Fails if any file has an invalid syntax or
    // edition.
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kFileEditionsNotEqual, GetEffectiveEdition, DescribeEdition));
    // Like syntax and edition, file-level features influence how the whole file
    // must be interpreted, e.g., whether fields have explicit presence.
    INTR_RETURN_IF_ERROR(CheckPropertyEqualForAllItems(
        options, kFileFeaturesNotEqual, GetOptionsFeatures<FileWithSource>,
        DescribeOptionsFeatures));
    if (!file_problems.empty()) {
      problems.AddFileProblems(file_name, std::move(file_problems));
      continue;
    }
    INTR_ASSIGN_OR_RETURN(*merged_set.add_file(),
                          MergeCompatibleFiles(files, problems));
  }
  return merged_set;
}

// Collects the symbols defined in the inputs (packages, messages, enums, enum
// values, fields, oneofs and extensions) and reports problems for duplicate
// symbol definitions.
class Symbols {
 public:
  explicit Symbols(const InputFiles& inputs) {
    for (std::string_view file_name : inputs.file_names_in_order) {
      for (const FileWithSource& file : inputs.files_by_name.at(file_name)) {
        AddFile(file);
      }
    }
  }

  // Adds a problem for each symbol which has definitions with different kinds,
  // i.e., which would be defined multiple times in the merged set.
  void AddProblemsForDuplicates(Problems& problems) const {
    for (const auto& [full_name, definitions] : definitions_by_full_name_) {
      if (definitions.sources_by_kind.size() <= 1) {
        continue;
      }
      const std::vector<ExtendedStatus> symbol_problems = {
          CreateErrorExtendedStatus(
              kSymbolDefinedMultipleTimes,
              std::format("Symbol '{}' is defined as {}.", full_name,
                          DescribeSources(definitions.sources_by_kind,
                                          std::identity())))};
      for (const std::string& owner : definitions.owners) {
        problems.AddSymbolProblems(owner, symbol_problems);
      }
    }
  }

 private:
  // All definitions of a symbol.
  struct Definitions {
    // The names of the inputs which define the symbol, by kind (e.g., "a
    // message" or "a value of enum 'pkg.Enum'"). Definitions with multiple,
    // different kinds are duplicate symbols.
    absl::btree_map<std::string, std::vector<std::string_view>> sources_by_kind;
    // The full names of the types and extensions to be omitted if the symbol
    // has definitions with different kinds. Almost always there is exactly one
    // owner, so store as a vector without duplicates.
    std::vector<std::string> owners;
  };

  // Helpers for the constructor.

  void AddFile(const FileWithSource& file) {
    AddPackage(file.descriptor->package(), file.source_name);
    VisitFileDescriptorProto(
        *file.descriptor,
        {
            .on_message =
                [&](const MessageVisitContext& ctx, const DescriptorProto&) {
                  AddDefinition(ctx.full_name, /*kind=*/"a message",
                                /*owner=*/ctx.full_name, file.source_name);
                },
            .on_field =
                [&](const FieldVisitContext& ctx, const FieldDescriptorProto&) {
                  AddDefinition(ctx.full_name, /*kind=*/"a field",
                                /*owner=*/ctx.scope, file.source_name);
                },
            .on_oneof =
                [&](const OneofVisitContext& ctx, const OneofDescriptorProto&) {
                  AddDefinition(ctx.full_name, /*kind=*/"a oneof",
                                /*owner=*/ctx.scope, file.source_name);
                },
            .on_enum =
                [&](const EnumVisitContext& ctx, const EnumDescriptorProto&) {
                  AddDefinition(ctx.full_name, /*kind=*/"an enum",
                                /*owner=*/ctx.full_name, file.source_name);
                },
            .on_enum_value =
                [&](const EnumValueVisitContext& ctx,
                    const EnumValueDescriptorProto&) {
                  AddDefinition(ctx.full_name,
                                /*kind=*/
                                std::format("a value of enum '{}'",
                                            ctx.parent_enum_full_name),
                                /*owner=*/ctx.parent_enum_full_name,
                                file.source_name);
                },
            .on_extension =
                [&](const ExtensionVisitContext& ctx,
                    const FieldDescriptorProto&) {
                  AddDefinition(ctx.full_name, /*kind=*/"an extension",
                                /*owner=*/ctx.full_name, file.source_name);
                },
        });
  }

  // Packages are symbols, too, e.g., package 'pkg.Foo' in file 'a.proto'
  // collides with message 'Foo' in package 'pkg' in file 'b.proto'.
  void AddPackage(std::string_view package, std::string_view source_name) {
    if (package.empty()) {
      return;
    }
    // Add definitions for all parent packages (including 'package' itself).
    // Don't add any owners - only the types colliding with a package are
    // omitted, not the entire package.
    for (size_t end = package.find('.');; end = package.find('.', end + 1)) {
      std::string_view parent_package = package.substr(0, end);
      std::vector<std::string_view>& sources =
          definitions_by_full_name_[parent_package]
              .sources_by_kind["a package"];
      // Many files of an input usually share the same package.
      if (!absl::c_linear_search(sources, source_name)) {
        sources.push_back(source_name);
      }
      if (end == std::string_view::npos) {
        break;
      }
    }
  }

  void AddDefinition(std::string_view full_name, std::string_view kind,
                     std::string_view owner, std::string_view source_name) {
    Definitions& definitions = definitions_by_full_name_[full_name];
    auto [it, inserted] = definitions.sources_by_kind.try_emplace(kind);
    if (inserted && !absl::c_linear_search(definitions.owners, owner)) {
      definitions.owners.emplace_back(owner);
    }
    it->second.push_back(source_name);
  }

  // The definitions for each symbol in all inputs. For example, if we have only
  // one entry for an enum value:
  //   {
  //     "pkg.ZERO": {
  //       .sources_by_kind = {
  //         "a value of enum 'pkg.NewName'": {"fds_2"},
  //         "a value of enum 'pkg.OldName'": {"fds_1", "fds_3"},
  //       },
  //       .owners = {"pkg.OldName", "pkg.NewName"},
  //     },
  //   }
  absl::btree_map<std::string, Definitions> definitions_by_full_name_;
};

// Collects the numbers which the extensions in the inputs use for their
// extendees and reports problems for numbers which are used by more than one
// extension of the same extendee, e.g., by a renamed extension or by unrelated
// extensions from different inputs.
class ExtensionNumbers {
 public:
  explicit ExtensionNumbers(const InputFiles& inputs) {
    for (std::string_view file_name : inputs.file_names_in_order) {
      for (const FileWithSource& file : inputs.files_by_name.at(file_name)) {
        VisitFileDescriptorProto(
            *file.descriptor,
            {.on_extension = [&](const ExtensionVisitContext& ctx,
                                 const FieldDescriptorProto& extension) {
              const std::string_view extendee =
                  absl::StripPrefix(extension.extendee(), ".");
              SourcesByExtension& sources_by_extension =
                  extensions_by_extendee_and_number_[{extendee,
                                                      extension.number()}];
              sources_by_extension[ctx.full_name].push_back(file.source_name);
            }});
      }
    }
  }

  // Adds a problem for each extension which uses a number that is used by
  // another extension of the same extendee as well.
  void AddProblemsForDuplicates(Problems& problems) const {
    for (const auto& [extendee_and_number, sources_by_extension] :
         extensions_by_extendee_and_number_) {
      if (sources_by_extension.size() <= 1) {
        continue;
      }
      ExtendedStatus extension_problem = CreateErrorExtendedStatus(
          kExtensionNumberUsedMultipleTimes,
          std::format("Extension number {} of message '{}' is used by {}.",
                      extendee_and_number.second, extendee_and_number.first,
                      DescribeSources(sources_by_extension,
                                      [](const std::string& extension_name) {
                                        return std::format("extension '{}'",
                                                           extension_name);
                                      })));
      for (const auto& [extension_name, _] : sources_by_extension) {
        problems.AddSymbolProblems(extension_name, {extension_problem});
      }
    }
  }

 private:
  // The names of the inputs which define an extension, by full name of the
  // extension.
  using SourcesByExtension =
      absl::btree_map<std::string, std::vector<std::string_view>>;

  // The extensions which use each number of each extendee, e.g., for a renamed
  // extension:
  //   {
  //     {"pkg.Extendee", 100}: {
  //       "pkg.new_name": {"fds_2"},
  //       "pkg.old_name": {"fds_1", "fds_3"},
  //     },
  //   }
  absl::btree_map<std::pair<std::string_view, int32_t>, SourcesByExtension>
      extensions_by_extendee_and_number_;
};

// Adds a problem for each top-level symbol (message, enum or extension) which
// is defined in different files in different inputs.
void AddProblemsForSymbolsInDifferentFiles(const InputFiles& inputs,
                                           Problems& problems) {
  using SourcesByFileName =
      absl::btree_map<std::string_view, std::vector<std::string_view>>;
  absl::flat_hash_map<std::string, SourcesByFileName> sources_by_file_by_symbol;
  for (std::string_view file_name : inputs.file_names_in_order) {
    for (const FileWithSource& file : inputs.files_by_name.at(file_name)) {
      VisitFileDescriptorProto(
          *file.descriptor,
          {.on_definition = [&](const DescriptorVisitContext& ctx) {
            const bool is_top_level_symbol =
                ctx.parent_message == nullptr &&
                (ctx.kind == DescriptorKind::kMessage ||
                 ctx.kind == DescriptorKind::kEnum ||
                 ctx.kind == DescriptorKind::kExtension);
            if (is_top_level_symbol) {
              sources_by_file_by_symbol[ctx.full_name][file_name].push_back(
                  file.source_name);
            }
          }});
    }
  }
  for (const auto& [full_name, sources_by_file] : sources_by_file_by_symbol) {
    if (sources_by_file.size() <= 1) {
      continue;
    }
    problems.AddSymbolProblems(
        full_name,
        {CreateErrorExtendedStatus(
            kSymbolDefinedInDifferentFiles,
            std::format("Symbol '{}' is defined in {}.", full_name,
                        DescribeSources(
                            sources_by_file, [](std::string_view file_name) {
                              return std::format("file '{}'", file_name);
                            })))});
  }
}

// A graph modeling the dependencies between all files and all symbols
// (messages, enums and extensions) of the inputs, annotated with their
// problems. A symbol cannot be supported, and is thus omitted, if a node with
// problems is reachable from it.
//
// The nodes of the graph are files and symbols (including map entry messages).
// An edge from A to B means that A can only be supported if B can be supported.
// If B is omitted, A has to be omitted as well:
//  - Top-level symbols depend on their file.
//  - Nested symbols depend on their enclosing message.
//  - Messages depend on the types of their fields.
//  - Extensions depend on their extendee and their value type.
//
// The edges of a symbol are the union of the edges of all of its definitions in
// the inputs. For example, a top-level type may depend on multiple files if it
// is defined in different files in different inputs, or a message type having
// exactly one field in every input may depend on multiple types if the inputs
// disagree on the type. A node can also represent multiple types of symbols,
// e.g., if the same full name is used for a message in one input and an enum in
// another input.
class DependencyGraph {
 public:
  // Builds the graph from all definitions in 'inputs'. 'problems' are the
  // problems found in 'inputs'.
  static absl::StatusOr<DependencyGraph> Build(const InputFiles& inputs,
                                               const Problems& problems) {
    DependencyGraph graph(problems);
    for (std::string_view file_name : inputs.file_names_in_order) {
      for (const FileWithSource& file : inputs.files_by_name.at(file_name)) {
        INTR_RETURN_IF_ERROR(graph.AddNodesAndDependenciesForFile(file));
      }
    }
    graph.MarkOmittedNodes();
    return graph;
  }

  // Returns true if the symbol itself or any of its direct or indirect
  // dependencies has problems.
  bool IsOmitted(std::string_view symbol_name) const {
    auto it = symbol_node_ids_.find(symbol_name);
    return it != symbol_node_ids_.end() && nodes_[it->second].omitted;
  }

  // Returns the problems of the symbol itself and of all of its direct and
  // indirect dependencies. Each problem is included only once and problems of
  // closer dependencies come first. Returns an empty list if the symbol isn't
  // omitted.
  std::vector<ExtendedStatus> CollectProblems(
      std::string_view symbol_name) const {
    auto it = symbol_node_ids_.find(symbol_name);
    if (it == symbol_node_ids_.end()) {
      return {};
    }
    NodeId symbol_node = it->second;
    if (!nodes_[symbol_node].omitted) {
      return {};
    }
    // Breadth-first search, so that the problems of closer dependencies come
    // first. Nodes which aren't omitted can be skipped since no problems are
    // reachable from them.
    std::vector<ExtendedStatus> problems;
    std::vector<NodeId> queue = {symbol_node};
    absl::flat_hash_set<NodeId> visited = {symbol_node};
    for (size_t i = 0; i < queue.size(); ++i) {
      const Node& node = nodes_[queue[i]];
      absl::c_copy(GetOwnProblems(node), std::back_inserter(problems));
      for (NodeId dependency : node.dependencies) {
        if (nodes_[dependency].omitted && visited.insert(dependency).second) {
          queue.push_back(dependency);
        }
      }
    }
    return problems;
  }

 private:
  using NodeId = size_t;

  enum class NodeType {
    kFile,
    kSymbol,  // A message or enum type or an extension.
  };

  // A file or a symbol.
  struct Node {
    // The name of the file or the full name of the symbol.
    std::string name;
    NodeType type;
    // The nodes which this node depends on, without duplicates: the file or the
    // enclosing message (for symbols) followed by the types of all fields (for
    // messages) or the extendee and value type (for extensions). The order
    // determines the order in which problems are reported transitively.
    std::vector<NodeId> dependencies;
    // Whether a node with problems is reachable from this node (including the
    // node itself).
    bool omitted = false;
  };

  explicit DependencyGraph(const Problems& problems) : problems_(problems) {}

  // Returns the problems of the node itself (not of its dependencies).
  absl::Span<const ExtendedStatus> GetOwnProblems(const Node& node) const {
    return node.type == NodeType::kFile
               ? problems_.GetFileProblems(node.name)
               : problems_.GetSymbolProblems(node.name);
  }

  // Helpers for Build().

  absl::Status AddNodesAndDependenciesForFile(const FileWithSource& file) {
    const NodeId file_node = GetOrAddFileNode(file.descriptor->name());
    // The node which a definition is contained in: the file for top-level
    // definitions and the enclosing message for nested definitions.
    const auto get_scope_node = [&](const DescriptorVisitContext& ctx) {
      return ctx.parent_message == nullptr ? file_node
                                           : GetOrAddSymbolNode(ctx.scope);
    };

    // Note: "contained in"-dependencies are usually the first outgoing
    // dependencies added to each node, which is guaranteed by the pre-order
    // traversal of the visitor unless a symbol has multiple definitions in
    // files with different names. In that case we accept that the dependency
    // ordering is not strictly "file-dependencies first" - it only affects
    // graph traversal order and thus problem reporting order.
    return TryVisitFileDescriptorProto(
        *file.descriptor,
        {
            .on_message =
                [&](const MessageVisitContext& ctx, const DescriptorProto&) {
                  // Add "contained in"-dependency on file or parent message.
                  AddDependency(GetOrAddSymbolNode(ctx.full_name),
                                get_scope_node(ctx));
                  return absl::OkStatus();
                },
            .on_field =
                [&](const FieldVisitContext& ctx,
                    const FieldDescriptorProto& field) {
                  if (!field.has_type_name()) {
                    return absl::OkStatus();
                  }
                  // Add "depends on"-dependency from enclosing message to field
                  // type (including map entry messages).
                  return AddTypeDependency(GetOrAddSymbolNode(ctx.scope),
                                           field.type_name(),
                                           /*used_by=*/ctx.full_name, file);
                },
            .on_enum =
                [&](const EnumVisitContext& ctx, const EnumDescriptorProto&) {
                  // Add "contained in"-dependency on file or parent message.
                  AddDependency(GetOrAddSymbolNode(ctx.full_name),
                                get_scope_node(ctx));
                  return absl::OkStatus();
                },
            .on_extension =
                [&](const ExtensionVisitContext& ctx,
                    const FieldDescriptorProto& extension) -> absl::Status {
              const NodeId node = GetOrAddSymbolNode(ctx.full_name);
              // Add "contained in"-dependency on file or parent message.
              AddDependency(node, get_scope_node(ctx));

              // Add "depends on"-dependencies from extension to extendee and
              // value type.
              INTR_RETURN_IF_ERROR(AddTypeDependency(node, extension.extendee(),
                                                     /*used_by=*/ctx.full_name,
                                                     file));
              if (extension.has_type_name()) {
                INTR_RETURN_IF_ERROR(
                    AddTypeDependency(node, extension.type_name(),
                                      /*used_by=*/ctx.full_name, file));
              }
              return absl::OkStatus();
            },
        });
  }

  NodeId GetOrAddFileNode(std::string_view file_name) {
    auto [it, inserted] = file_node_ids_.try_emplace(file_name, nodes_.size());
    if (inserted) {
      nodes_.push_back(
          {.name = std::string(file_name), .type = NodeType::kFile});
    }
    return it->second;
  }

  NodeId GetOrAddSymbolNode(std::string_view full_name) {
    auto [it, inserted] =
        symbol_node_ids_.try_emplace(full_name, nodes_.size());
    if (inserted) {
      nodes_.push_back(
          {.name = std::string(full_name), .type = NodeType::kSymbol});
    }
    return it->second;
  }

  void AddDependency(NodeId node, NodeId dependency) {
    std::vector<NodeId>& dependencies = nodes_[node].dependencies;
    if (!absl::c_linear_search(dependencies, dependency)) {
      dependencies.push_back(dependency);
    }
  }

  // Adds to 'node' a dependency on the node corresponding to 'type_name' (a
  // fully qualified type name coming directly from a descriptor proto, starting
  // with a dot).
  absl::Status AddTypeDependency(NodeId node, std::string_view type_name,
                                 std::string_view used_by,
                                 const FileWithSource& file) {
    // Protoc always generates fully qualified type names (with a leading dot).
    // Resolving relative names would require implementing Protobuf's scoping
    // rules.
    if (!absl::ConsumePrefix(&type_name, ".")) {
      return absl::InvalidArgumentError(std::format(
          "Type name '{}' used by '{}' in file '{}' in '{}' is not fully "
          "qualified (expected a leading '.')",
          type_name, used_by, file.descriptor->name(), file.source_name));
    }
    AddDependency(node, GetOrAddSymbolNode(type_name));
    return absl::OkStatus();
  }

  // Computes the nodes' "omitted" properties, i.e., whether a node with
  // problems is reachable from a given node (including the node itself).
  void MarkOmittedNodes() {
    // Compute reversed graph and mark all nodes which have own problems as
    // "omitted".
    std::vector<std::vector<NodeId>> dependents(nodes_.size());
    std::vector<NodeId> to_visit;
    for (NodeId node = 0; node < nodes_.size(); ++node) {
      for (NodeId dependency : nodes_[node].dependencies) {
        dependents[dependency].push_back(node);
      }
      if (!GetOwnProblems(nodes_[node]).empty()) {
        nodes_[node].omitted = true;
        to_visit.push_back(node);
      }
    }
    // Expand "omitted" marking with a depth-first search over the reversed
    // graph.
    while (!to_visit.empty()) {
      NodeId node = to_visit.back();
      to_visit.pop_back();
      for (NodeId dependent : dependents[node]) {
        if (!nodes_[dependent].omitted) {
          nodes_[dependent].omitted = true;
          to_visit.push_back(dependent);
        }
      }
    }
  }

  std::vector<Node> nodes_;
  absl::flat_hash_map<std::string, NodeId> file_node_ids_;
  absl::flat_hash_map<std::string, NodeId> symbol_node_ids_;
  const Problems& problems_;
};

absl::btree_map<std::string, MergedTypeInfo> GetMergedTypes(
    const FileDescriptorSet& merged_set, const InputFiles& inputs) {
  absl::btree_map<std::string, MergedTypeInfo> merged_types;
  for (const FileDescriptorProto& merged_file : merged_set.file()) {
    // A type may be defined in only some of the input files.
    absl::flat_hash_map<std::string, std::vector<std::string>>
        sources_by_type_name;
    for (const FileWithSource& file :
         inputs.files_by_name.at(merged_file.name())) {
      for (const std::string& type_name :
           CollectNamesFromFile(*file.descriptor, {.type_names = true})) {
        sources_by_type_name[type_name].emplace_back(file.source_name);
      }
    }
    for (const std::string& type_name :
         CollectNamesFromFile(merged_file, {.type_names = true})) {
      merged_types[type_name] = {
          .file_name = merged_file.name(),
          .source_names = std::move(sources_by_type_name.at(type_name))};
    }
  }
  return merged_types;
}

void RemoveOmittedSymbolsFromMergedSet(const DependencyGraph& graph,
                                       FileDescriptorSet& set) {
  VisitFileDescriptorSet(
      set, {.remove_definition_if = [&](const DescriptorVisitContext& ctx) {
        return graph.IsOmitted(ctx.full_name);
      }});
}

// Updates the imports in all files in the given file descriptor set following
// the IWYU principle.
//
// The imports of the inputs are ignored since omitting types and files could
// leave unused or invalid imports behind. Import cycles aren't detected.
// Merging could create them in theory, but this is very unlikely.
absl::Status GenerateImports(FileDescriptorSet& set) {
  absl::flat_hash_map<std::string, std::string> file_name_by_type_name;
  for (const FileDescriptorProto& file : set.file()) {
    for (const std::string& type_name :
         CollectNamesFromFile(file, {.type_names = true})) {
      file_name_by_type_name[type_name] = file.name();
    }
  }

  for (FileDescriptorProto& file : *set.mutable_file()) {
    // Sort imports lexicographically. We could take the sorting order of the
    // inputs into account using OrderedUnion(), but in practice most inputs
    // have sorted imports anyways so we save the additional complexity.
    absl::btree_set<std::string> imports;
    for (const std::string& type_name :
         CollectNamesFromFile(file, {.used_type_names = true})) {
      auto it = file_name_by_type_name.find(type_name);
      // Types which are used by non-omitted symbols are never omitted, so this
      // can only happen if the inputs aren't self-contained.
      if (it == file_name_by_type_name.end()) {
        return absl::InvalidArgumentError(
            std::format("Type '{}' used in file '{}' of at least one input is "
                        "not defined in any input",
                        type_name, file.name()));
      }
      if (it->second != file.name()) {
        imports.insert(it->second);
      }
    }

    file.clear_dependency();
    file.mutable_dependency()->Add(imports.begin(), imports.end());

    // Public imports aren't needed since the generated imports are all direct
    // imports.
    file.clear_public_dependency();
    // Option imports aren't needed since they are not required for loading
    // descriptors (custom options are already interpreted).
    file.clear_option_dependency();
  }
  return absl::OkStatus();
}

absl::flat_hash_map<absl::Span<const int32_t>, const SourceCodeInfo::Location*>
LocationsAsMap(const RepeatedPtrField<SourceCodeInfo::Location>& locations) {
  absl::flat_hash_map<absl::Span<const int32_t>,
                      const SourceCodeInfo::Location*>
      locations_by_path;
  for (const SourceCodeInfo::Location& location : locations) {
    if (!location.leading_comments().empty() ||
        !location.trailing_comments().empty()) {
      locations_by_path.try_emplace(location.path(), &location);
    }
  }
  return locations_by_path;
}

void TryInsertNonEmptyCommentsFromFile(
    const FileDescriptorProto& file,
    absl::flat_hash_map<std::string, const SourceCodeInfo::Location*>&
        locations_by_symbol) {
  absl::flat_hash_map<absl::Span<const int32_t>,
                      const SourceCodeInfo::Location*>
      locations_by_path = LocationsAsMap(file.source_code_info().location());

  if (locations_by_path.empty()) {
    return;
  }

  VisitFileDescriptorProto(
      file, {.on_definition = [&](const DescriptorVisitContext& ctx) {
        if (auto it = locations_by_path.find(ctx.path);
            it != locations_by_path.end()) {
          locations_by_symbol.try_emplace(ctx.full_name, it->second);
        }
      }});
}

void TransferSourceCodeInfo(const InputFiles& inputs,
                            FileDescriptorSet& merged_set) {
  for (FileDescriptorProto& merged_file : *merged_set.mutable_file()) {
    // Collect comments from inputs. If multiple inputs have a
    // SourceCodeInfo.Location for the same symbol, the first input **with a
    // non-empty comment** wins. This correctly handles skill file descriptor
    // sets which typically have comments stripped from unused messages. E.g.,
    // skill A and skill B might have the same definition of message M, but M
    // might have no comments in either skill's file descriptor set because it's
    // not in the transitive dependencies of the parameter/return value message.
    absl::flat_hash_map<std::string, const SourceCodeInfo::Location*>
        locations_by_symbol;
    for (const FileWithSource& input_file :
         inputs.files_by_name.at(merged_file.name())) {
      TryInsertNonEmptyCommentsFromFile(*input_file.descriptor,
                                        locations_by_symbol);
    }

    if (locations_by_symbol.empty()) {
      continue;
    }

    // Transfer comments to merged file.
    VisitFileDescriptorProto(
        merged_file, {.on_definition = [&](const DescriptorVisitContext& ctx) {
          auto it = locations_by_symbol.find(ctx.full_name);
          if (it == locations_by_symbol.end()) {
            return;
          }
          const SourceCodeInfo::Location& src = *it->second;
          SourceCodeInfo::Location& dst =
              *merged_file.mutable_source_code_info()->add_location();

          dst.mutable_path()->Add(ctx.path.begin(), ctx.path.end());
          // A valid 'span' is required. Since line/column numbers have no
          // meaning in the merged file descriptor we just use a fixed value of
          // {0, 0, 0} (meaning "line 0, columns 0 to 0").
          dst.mutable_span()->Resize(3, 0);

          // Copy leading and trailing comments but ignore all detached comments
          // since it's not clear where to put them in the merged file.
          if (!src.leading_comments().empty()) {
            dst.set_leading_comments(src.leading_comments());
          }
          if (!src.trailing_comments().empty()) {
            dst.set_trailing_comments(src.trailing_comments());
          }
        }});
  }
}

// Checks that the merged set can be loaded into a DescriptorPool. This is a
// safety net for problems which merging doesn't detect/handle to make sure we
// never return an invalid set which cannot be loaded.
absl::Status ValidateMergedSet(const FileDescriptorSet& merged_set) {
  SimpleDescriptorDatabase database;
  for (const FileDescriptorProto& file : merged_set.file()) {
    if (!database.AddUnowned(&file)) {
      return absl::InvalidArgumentError(
          std::format("Merged file descriptor set is invalid: File '{}' cannot "
                      "be added to a descriptor database",
                      file.name()));
    }
  }
  DescriptorPoolErrorCollector error_collector;
  DescriptorPool pool(&database, &error_collector);
  for (const FileDescriptorProto& file : merged_set.file()) {
    if (pool.FindFileByName(file.name()) == nullptr) {
      return absl::InvalidArgumentError(
          std::format("Merged file descriptor set is invalid: {}",
                      error_collector.GetErrorsJoined()));
    }
  }
  return absl::OkStatus();
}

// Shared helper for GetOmittedTypes() and GetOmittedExtensions() below.
absl::btree_map<std::string, OmittedSymbolInfo> GetOmittedSymbols(
    absl::Span<const NamedFileDescriptorSet> sets, const DependencyGraph& graph,
    const CollectNamesOptions& options,
    absl::FunctionRef<ExtendedStatus(std::string_view symbol_name)>
        create_status) {
  absl::btree_map<std::string, OmittedSymbolInfo> omitted_symbols;
  // Outer loop = inputs and inner loop = files, so that the source names are in
  // input order even if a symbol is defined in different files.
  for (const NamedFileDescriptorSet& set : sets) {
    for (const FileDescriptorProto& file : set.file_descriptor_set->file()) {
      for (const std::string& symbol_name :
           CollectNamesFromFile(file, options)) {
        if (!graph.IsOmitted(symbol_name)) {
          continue;
        }
        auto [it, inserted] = omitted_symbols.try_emplace(symbol_name);
        OmittedSymbolInfo& info = it->second;
        if (inserted) {
          info.status = create_status(symbol_name);
        }
        // An (invalid) input may define a symbol in more than one file.
        if (info.source_names.empty() || info.source_names.back() != set.name) {
          info.source_names.emplace_back(set.name);
        }
      }
    }
  }
  return omitted_symbols;
}

// Returns all omitted types with additional information including a status
// containing the problems of the type itself and any of its direct and indirect
// dependencies in the graph.
absl::btree_map<std::string, OmittedSymbolInfo> GetOmittedTypes(
    absl::Span<const NamedFileDescriptorSet> sets,
    const DependencyGraph& graph) {
  return GetOmittedSymbols(
      sets, graph, {.type_names = true}, [&](std::string_view type_name) {
        return CreateErrorExtendedStatus(
            kTypeCannotBeSupported,
            std::format(
                "Type '{}' cannot be supported. The type itself and/or any "
                "of its direct and indirect dependencies are defined by "
                "multiple inputs in different, incompatible versions.",
                type_name),
            {.context = graph.CollectProblems(type_name)});
      });
}

// Returns all omitted extensions with additional information including a status
// containing the problems of the extension itself and any of its direct and
// indirect dependencies in the graph.
absl::btree_map<std::string, OmittedSymbolInfo> GetOmittedExtensions(
    absl::Span<const NamedFileDescriptorSet> sets,
    const DependencyGraph& graph) {
  return GetOmittedSymbols(
      sets, graph, {.extension_names = true},
      [&](std::string_view extension_name) {
        return CreateErrorExtendedStatus(
            kExtensionCannotBeSupported,
            std::format(
                "Extension '{}' cannot be supported. The extension itself "
                "and/or any of its direct and indirect dependencies are "
                "defined by multiple inputs in different, incompatible "
                "versions.",
                extension_name),
            {.context = graph.CollectProblems(extension_name)});
      });
}

void LogProblems(const Problems& problems,
                 const PartiallyMergeFileDescriptorSetsResult& result) {
  if (problems.IsEmpty()) {
    return;
  }

  // Log summary statement.
  const auto describe_omitted =
      [](std::string_view kind,
         const absl::btree_map<std::string, OmittedSymbolInfo>& omitted) {
        if (omitted.empty()) {
          return std::string();
        }
        return std::format(" Omitted {} ({}): {}.", kind, omitted.size(),
                           absl::StrJoin(std::views::keys(omitted), ", "));
      };
  LOG(WARNING) << "Conflicting descriptors encountered when merging file "
                  "descriptor sets."
               << describe_omitted("types", result.omitted_types)
               << describe_omitted("extensions", result.omitted_extensions);

  // Log each problem once.
  for (const ExtendedStatus& problem : problems.GetAllProblems()) {
    // The problem message includes the name of the problem owner (file or
    // symbol) so we don't need to print that separately.
    LOG(WARNING) << std::format("Problem: {} ({}): {}", problem.title(),
                                problem.status_code().code(),
                                problem.user_report().message());
  }
}

}  // namespace

absl::StatusOr<PartiallyMergeFileDescriptorSetsResult>
PartiallyMergeFileDescriptorSets(
    absl::Span<const NamedFileDescriptorSet> sets) {
  INTR_ASSIGN_OR_RETURN(const InputFiles inputs, GroupFilesByName(sets));
  Problems problems;
  INTR_ASSIGN_OR_RETURN(FileDescriptorSet merged_set,
                        MergeAllFiles(inputs, problems));
  Symbols(inputs).AddProblemsForDuplicates(problems);
  AddProblemsForSymbolsInDifferentFiles(inputs, problems);
  ExtensionNumbers(inputs).AddProblemsForDuplicates(problems);
  INTR_ASSIGN_OR_RETURN(const DependencyGraph graph,
                        DependencyGraph::Build(inputs, problems));
  RemoveOmittedSymbolsFromMergedSet(graph, merged_set);
  INTR_RETURN_IF_ERROR(GenerateImports(merged_set));
  TransferSourceCodeInfo(inputs, merged_set);

  INTR_RETURN_IF_ERROR(ValidateMergedSet(merged_set));

  PartiallyMergeFileDescriptorSetsResult result;
  result.merged_set = std::move(merged_set);
  result.merged_types = GetMergedTypes(result.merged_set, inputs);
  result.omitted_types = GetOmittedTypes(sets, graph);
  result.omitted_extensions = GetOmittedExtensions(sets, graph);

  LogProblems(problems, result);

  return result;
}

}  // namespace intrinsic::executive
