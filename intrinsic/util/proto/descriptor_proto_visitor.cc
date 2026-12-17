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

#include "intrinsic/util/proto/descriptor_proto_visitor.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/nullability.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/repeated_ptr_field.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace {

using ::google::protobuf::DescriptorProto;
using ::google::protobuf::EnumDescriptorProto;
using ::google::protobuf::EnumValueDescriptorProto;
using ::google::protobuf::FieldDescriptorProto;
using ::google::protobuf::FileDescriptorProto;
using ::google::protobuf::FileDescriptorSet;
using ::google::protobuf::MethodDescriptorProto;
using ::google::protobuf::OneofDescriptorProto;
using ::google::protobuf::RepeatedPtrField;
using ::google::protobuf::ServiceDescriptorProto;

std::string JoinFullName(std::string_view scope, std::string_view name) {
  return scope.empty() ? std::string(name) : std::format("{}.{}", scope, name);
}

// Returns the field 'field' of 'proto' as a const or mutable reference,
// depending on kMutable. Only works for fields with a mutable_*() accessor,
// i.e., message, string, bytes and repeated fields.
#define INTR_GET_FIELD(proto, field)       \
  [&]() -> decltype(auto) {                \
    if constexpr (kMutable) {              \
      return (*(proto).mutable_##field()); \
    } else {                               \
      return ((proto).field());            \
    }                                      \
  }()

template <bool kMutable, bool kFallible>
class FileVisitor {
 public:
  using Callbacks =
      internal_descriptor_proto_visitor::Callbacks<kMutable, kFallible>;
  template <typename T>
  using Ref = Callbacks::template Ref<T>;

  static absl::Status VisitFile(Ref<FileDescriptorProto> file,
                                const Callbacks& callbacks) {
    // Copied before the package could be renamed by a callback. All provided
    // scopes and names correspond to the unmutated input.
    const std::string package = file.package();
    INTR_RETURN_IF_ERROR(
        InvokeIfSet(callbacks.on_file, FileVisitContext{}, file));
    FileVisitor visitor(file, callbacks);
    INTR_RETURN_IF_ERROR(visitor.VisitMessages(
        INTR_GET_FIELD(file, message_type), /*scope=*/package,
        /*parent_message=*/nullptr,
        FileDescriptorProto::kMessageTypeFieldNumber));
    INTR_RETURN_IF_ERROR(visitor.VisitEnums(
        INTR_GET_FIELD(file, enum_type), /*scope=*/package,
        /*parent_message=*/nullptr, FileDescriptorProto::kEnumTypeFieldNumber));
    INTR_RETURN_IF_ERROR(
        visitor.VisitServices(INTR_GET_FIELD(file, service), package));
    INTR_RETURN_IF_ERROR(visitor.VisitExtensions(
        INTR_GET_FIELD(file, extension), /*scope=*/package,
        /*parent_message=*/nullptr,
        FileDescriptorProto::kExtensionFieldNumber));
    return absl::OkStatus();
  }

 private:
  FileVisitor(const FileDescriptorProto& file, const Callbacks& callbacks)
      : file_(file), callbacks_(callbacks) {}

  absl::Status VisitMessages(
      Ref<RepeatedPtrField<DescriptorProto>> messages, std::string_view scope,
      const DescriptorProto* absl_nullable parent_message,
      int32_t field_number) {
    return VisitDefinitions<DescriptorProto, MessageVisitContext>(
        messages, DescriptorKind::kMessage, scope, parent_message, field_number,
        /*visit_definition=*/
        [&](Ref<DescriptorProto> message, const std::string& full_name,
            const MessageVisitContext& ctx) -> absl::Status {
          INTR_RETURN_IF_ERROR(
              InvokeIfSet(callbacks_.on_message, ctx, message));
          INTR_RETURN_IF_ERROR(VisitFields(INTR_GET_FIELD(message, field),
                                           /*scope=*/full_name, message));
          INTR_RETURN_IF_ERROR(VisitMessages(
              INTR_GET_FIELD(message, nested_type), /*scope=*/full_name,
              &message, DescriptorProto::kNestedTypeFieldNumber));
          INTR_RETURN_IF_ERROR(VisitEnums(
              INTR_GET_FIELD(message, enum_type), /*scope=*/full_name, &message,
              DescriptorProto::kEnumTypeFieldNumber));
          INTR_RETURN_IF_ERROR(VisitExtensions(
              INTR_GET_FIELD(message, extension), /*scope=*/full_name, &message,
              DescriptorProto::kExtensionFieldNumber));
          return VisitOneofs(INTR_GET_FIELD(message, oneof_decl),
                             /*scope=*/full_name, message);
        });
  }

  absl::Status VisitFields(Ref<RepeatedPtrField<FieldDescriptorProto>> fields,
                           std::string_view scope,
                           const DescriptorProto& parent_message) {
    return VisitDefinitions<FieldDescriptorProto, FieldVisitContext>(
        fields, DescriptorKind::kField, scope, &parent_message,
        DescriptorProto::kFieldFieldNumber,
        /*visit_definition=*/
        [&](Ref<FieldDescriptorProto> field, const std::string&,
            const FieldVisitContext& ctx) {
          return InvokeIfSet(callbacks_.on_field, ctx, field);
        });
  }

  absl::Status VisitOneofs(Ref<RepeatedPtrField<OneofDescriptorProto>> oneofs,
                           std::string_view scope,
                           const DescriptorProto& parent_message) {
    return VisitDefinitions<OneofDescriptorProto, OneofVisitContext>(
        oneofs, DescriptorKind::kOneof, scope, &parent_message,
        DescriptorProto::kOneofDeclFieldNumber,
        /*visit_definition=*/
        [&](Ref<OneofDescriptorProto> oneof, const std::string&,
            const OneofVisitContext& ctx) {
          return InvokeIfSet(callbacks_.on_oneof, ctx, oneof);
        });
  }

  absl::Status VisitEnums(Ref<RepeatedPtrField<EnumDescriptorProto>> enums,
                          std::string_view scope,
                          const DescriptorProto* absl_nullable parent_message,
                          int32_t field_number) {
    return VisitDefinitions<EnumDescriptorProto, EnumVisitContext>(
        enums, DescriptorKind::kEnum, scope, parent_message, field_number,
        /*visit_definition=*/
        [&](Ref<EnumDescriptorProto> enum_type, const std::string& full_name,
            const EnumVisitContext& ctx) -> absl::Status {
          INTR_RETURN_IF_ERROR(InvokeIfSet(callbacks_.on_enum, ctx, enum_type));
          // Like in C++, enum values are defined in the enum's enclosing scope,
          // so the scope for the enum values is 'scope' and not 'full_name'.
          return VisitEnumValues(INTR_GET_FIELD(enum_type, value),
                                 /*scope=*/scope, parent_message, enum_type,
                                 /*parent_enum_full_name=*/full_name);
        });
  }

  absl::Status VisitEnumValues(
      Ref<RepeatedPtrField<EnumValueDescriptorProto>> values,
      std::string_view scope,
      const DescriptorProto* absl_nullable parent_message,
      const EnumDescriptorProto& parent_enum,
      std::string_view parent_enum_full_name) {
    return VisitDefinitions<EnumValueDescriptorProto, EnumValueVisitContext>(
        values, DescriptorKind::kEnumValue, scope, parent_message,
        EnumDescriptorProto::kValueFieldNumber,
        /*visit_definition=*/
        [&](Ref<EnumValueDescriptorProto> value, const std::string&,
            const EnumValueVisitContext& ctx) {
          return InvokeIfSet(callbacks_.on_enum_value, ctx, value);
        },
        parent_enum, parent_enum_full_name);
  }

  absl::Status VisitExtensions(
      Ref<RepeatedPtrField<FieldDescriptorProto>> extensions,
      std::string_view scope,
      const DescriptorProto* absl_nullable parent_message,
      int32_t field_number) {
    return VisitDefinitions<FieldDescriptorProto, ExtensionVisitContext>(
        extensions, DescriptorKind::kExtension, scope, parent_message,
        field_number,
        /*visit_definition=*/
        [&](Ref<FieldDescriptorProto> extension, const std::string&,
            const ExtensionVisitContext& ctx) {
          return InvokeIfSet(callbacks_.on_extension, ctx, extension);
        });
  }

  absl::Status VisitServices(
      Ref<RepeatedPtrField<ServiceDescriptorProto>> services,
      std::string_view package) {
    return VisitDefinitions<ServiceDescriptorProto, ServiceVisitContext>(
        services, DescriptorKind::kService, /*scope=*/package,
        /*parent_message=*/nullptr, FileDescriptorProto::kServiceFieldNumber,
        /*visit_definition=*/
        [&](Ref<ServiceDescriptorProto> service, const std::string& full_name,
            const ServiceVisitContext& ctx) -> absl::Status {
          INTR_RETURN_IF_ERROR(
              InvokeIfSet(callbacks_.on_service, ctx, service));
          return VisitMethods(INTR_GET_FIELD(service, method),
                              /*scope=*/full_name);
        });
  }

  absl::Status VisitMethods(
      Ref<RepeatedPtrField<MethodDescriptorProto>> methods,
      std::string_view scope) {
    return VisitDefinitions<MethodDescriptorProto, MethodVisitContext>(
        methods, DescriptorKind::kMethod, scope, /*parent_message=*/nullptr,
        ServiceDescriptorProto::kMethodFieldNumber,
        /*visit_definition=*/
        [&](Ref<MethodDescriptorProto> method, const std::string&,
            const MethodVisitContext& ctx) {
          return InvokeIfSet(callbacks_.on_method, ctx, method);
        });
  }

  // Visits the definitions in a repeated field. 'visit_definition' is called
  // for every definition which isn't removed.
  template <typename Definition, typename Context, typename VisitDefinition,
            typename... ExtraContext>
  absl::Status VisitDefinitions(
      Ref<RepeatedPtrField<Definition>> definitions, DescriptorKind kind,
      std::string_view scope,
      const DescriptorProto* absl_nullable parent_message, int32_t field_number,
      const VisitDefinition& visit_definition,
      const ExtraContext&... extra_context) {
    path_.push_back(field_number);
    for (int i = 0; i < definitions.size();) {
      Ref<Definition> definition = definitions[i];
      const std::string full_name = JoinFullName(scope, definition.name());
      // Points into 'full_name' rather than into 'definition.name()' which may
      // be renamed by callbacks in the mutable flavors.
      const std::string_view name = std::string_view(full_name).substr(
          scope.empty() ? 0 : scope.size() + 1);
      path_.push_back(i);
      const Context ctx{
          MakeBaseContext(kind, name, full_name, scope, parent_message),
          extra_context...};
      INTR_ASSIGN_OR_RETURN(const bool remove, ShouldRemoveDefinition(ctx));
      if (remove) {
        if constexpr (kMutable) {
          definitions.DeleteSubrange(i, 1);
        }
        path_.pop_back();
        continue;
      }
      INTR_RETURN_IF_ERROR(InvokeIfSet(callbacks_.on_definition, ctx));
      INTR_RETURN_IF_ERROR(visit_definition(definition, full_name, ctx));
      path_.pop_back();
      ++i;
    }
    path_.pop_back();
    return absl::OkStatus();
  }

  DescriptorVisitContext MakeBaseContext(
      DescriptorKind kind, std::string_view name, std::string_view full_name,
      std::string_view scope,
      const DescriptorProto* absl_nullable parent_message) const {
    return {.kind = kind,
            .name = name,
            .full_name = full_name,
            .scope = scope,
            .path = path_,
            .file = file_,
            .parent_message = parent_message};
  }

  template <typename Callback, typename... Args>
  static absl::Status InvokeIfSet(const Callback& callback, Args&&... args) {
    if (!callback) {
      return absl::OkStatus();
    }
    if constexpr (kFallible) {
      return callback(std::forward<Args>(args)...);
    } else {
      callback(std::forward<Args>(args)...);
      return absl::OkStatus();
    }
  }

  absl::StatusOr<bool> ShouldRemoveDefinition(
      const DescriptorVisitContext& ctx) const {
    if constexpr (kMutable) {
      if (callbacks_.remove_definition_if) {
        return callbacks_.remove_definition_if(ctx);
      }
    }
    return false;
  }

  const FileDescriptorProto& file_;
  const Callbacks& callbacks_;
  // The path of the definition currently being visited.
  std::vector<int32_t> path_;
};

#undef INTR_GET_FIELD

}  // namespace

void VisitFileDescriptorProto(const FileDescriptorProto& file,
                              const DescriptorProtoCallbacks& callbacks) {
  const absl::Status status =
      FileVisitor</*kMutable=*/false, /*kFallible=*/false>::VisitFile(
          file, callbacks);
  DCHECK_OK(status);
}

void VisitFileDescriptorProto(
    FileDescriptorProto& file,
    const MutableDescriptorProtoCallbacks& callbacks) {
  const absl::Status status =
      FileVisitor</*kMutable=*/true, /*kFallible=*/false>::VisitFile(file,
                                                                     callbacks);
  DCHECK_OK(status);
}

absl::Status TryVisitFileDescriptorProto(
    const FileDescriptorProto& file,
    const FallibleDescriptorProtoCallbacks& callbacks) {
  return FileVisitor</*kMutable=*/false, /*kFallible=*/true>::VisitFile(
      file, callbacks);
}

absl::Status TryVisitFileDescriptorProto(
    FileDescriptorProto& file,
    const MutableFallibleDescriptorProtoCallbacks& callbacks) {
  return FileVisitor</*kMutable=*/true, /*kFallible=*/true>::VisitFile(
      file, callbacks);
}

void VisitFileDescriptorSet(const FileDescriptorSet& set,
                            const DescriptorProtoCallbacks& callbacks) {
  for (const FileDescriptorProto& file : set.file()) {
    VisitFileDescriptorProto(file, callbacks);
  }
}

void VisitFileDescriptorSet(FileDescriptorSet& set,
                            const MutableDescriptorProtoCallbacks& callbacks) {
  for (FileDescriptorProto& file : *set.mutable_file()) {
    VisitFileDescriptorProto(file, callbacks);
  }
}

absl::Status TryVisitFileDescriptorSet(
    const FileDescriptorSet& set,
    const FallibleDescriptorProtoCallbacks& callbacks) {
  for (const FileDescriptorProto& file : set.file()) {
    INTR_RETURN_IF_ERROR(TryVisitFileDescriptorProto(file, callbacks));
  }
  return absl::OkStatus();
}

absl::Status TryVisitFileDescriptorSet(
    FileDescriptorSet& set,
    const MutableFallibleDescriptorProtoCallbacks& callbacks) {
  for (FileDescriptorProto& file : *set.mutable_file()) {
    INTR_RETURN_IF_ERROR(TryVisitFileDescriptorProto(file, callbacks));
  }
  return absl::OkStatus();
}

}  // namespace intrinsic
