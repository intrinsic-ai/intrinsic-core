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

#ifndef INTRINSIC_UTIL_PROTO_DESCRIPTOR_PROTO_VISITOR_H_
#define INTRINSIC_UTIL_PROTO_DESCRIPTOR_PROTO_VISITOR_H_

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/types/span.h"
#include "google/protobuf/descriptor.pb.h"

namespace intrinsic {

// The kinds of definitions that can be visited.
enum class DescriptorKind {
  kMessage,
  kField,
  kOneof,
  kEnum,
  kEnumValue,
  kExtension,
  kService,
  kMethod,
};

// Common information about the definition currently being visited. Contexts
// are only valid for the duration of a callback invocation.
struct DescriptorVisitContext {
  // Kind of the definition that is currently visited.
  DescriptorKind kind;

  // The name of the definition, e.g., "field" or "MY_ENUM_VALUE".
  std::string_view name;

  // The full name of the definition without leading dot, e.g.,
  // "pkg.Msg.field". Equal to "<scope>.<name>" or "<name>" if 'scope' is empty.
  // Matches the full_name() of the corresponding Protobuf descriptor; in
  // particular, enum values are siblings of their enum, e.g., value 'ZERO' of
  // enum 'pkg.MyEnum' has the full name "pkg.ZERO".
  std::string_view full_name;

  // The scope of the definition: the package for top-level definitions, the
  // full name of the enclosing message for nested definitions, the enum's scope
  // for enum values, and the full name of the service for methods.
  std::string_view scope;

  // The path of the definition conforming to SourceCodeInfo.Location.path,
  // e.g., [4, 0, 2, 1] for field 1 of message 0 of a file (see
  // https://github.com/protocolbuffers/protobuf/blob/v36.0/src/google/protobuf/descriptor.proto#L1416).
  absl::Span<const int32_t> path;

  // The file which contains the definition.
  const google::protobuf::FileDescriptorProto& file;

  // The message which directly contains the definition (for fields, oneofs,
  // nested messages, nested enums and nested extensions) or which directly
  // contains the enum (for values of nested enums), nullptr otherwise.
  const google::protobuf::DescriptorProto* absl_nullable parent_message =
      nullptr;
};

// The contexts passed to the callbacks for specific kinds of definitions
// (e.g., 'MessageVisitContext' for 'on_message'). Can be extended with
// additional properties if necessary.

struct MessageVisitContext : DescriptorVisitContext {};
struct FieldVisitContext : DescriptorVisitContext {};
struct OneofVisitContext : DescriptorVisitContext {};
struct EnumVisitContext : DescriptorVisitContext {};

struct EnumValueVisitContext : DescriptorVisitContext {
  // The enum which contains the value.
  const google::protobuf::EnumDescriptorProto& parent_enum;

  // The full name of 'parent_enum', e.g., "pkg.MyEnum".
  std::string_view parent_enum_full_name;
};

struct ExtensionVisitContext : DescriptorVisitContext {};
struct ServiceVisitContext : DescriptorVisitContext {};
struct MethodVisitContext : DescriptorVisitContext {};

// The context passed to 'on_file'. Not derived from DescriptorVisitContext
// since a file is not a definition, i.e., it has no kind, name, scope, etc.
// Can be extended with additional properties if necessary.
struct FileVisitContext {};

namespace internal_descriptor_proto_visitor {

// Placeholder type for callbacks which are not available.
struct Unavailable {};

template <typename T>
inline constexpr bool kIsStatusOrStatusOr = false;
template <>
inline constexpr bool kIsStatusOrStatusOr<absl::Status> = true;
template <typename T>
inline constexpr bool kIsStatusOrStatusOr<absl::StatusOr<T>> = true;

// Like absl::AnyInvocable<Return(const Context&, Args...) const>, but rejects
// callables which return absl::Status or absl::StatusOr if Return is void
// (absl::AnyInvocable would silently discard errors).
template <typename Return, typename Context, typename... Args>
class CallbackInvocable
    : public absl::AnyInvocable<Return(const Context&, Args...) const> {
 public:
  CallbackInvocable() = default;
  // NOLINTNEXTLINE(google-explicit-constructor)
  CallbackInvocable(std::nullptr_t) noexcept {}

  template <typename F, typename Fn = std::decay_t<F>>
    requires(
        !std::is_same_v<Fn, CallbackInvocable> &&
        std::is_invocable_r_v<Return, const Fn&, const Context&, Args...> &&
        (!std::is_void_v<Return> ||
         !kIsStatusOrStatusOr<std::remove_cvref_t<
             std::invoke_result_t<const Fn&, const Context&, Args...>>>))
  CallbackInvocable(F&& f)  // NOLINT(google-explicit-constructor)
      : absl::AnyInvocable<Return(const Context&, Args...) const>(
            std::forward<F>(f)) {}
};

// Optional callbacks for the visit methods below. For each definition, the
// callbacks are called in the order in which they are defined in this struct.
//
// Use via the non-internal aliases below.
template <bool kMutable, bool kFallible>
struct Callbacks {
  template <typename T>
  using Ref = std::conditional_t<kMutable, T&, const T&>;

  template <typename Context, typename... Args>
  using Callback =
      CallbackInvocable<std::conditional_t<kFallible, absl::Status, void>,
                        Context, Args...>;

  template <typename Context, typename... Args>
  using PredicateCallback = CallbackInvocable<
      std::conditional_t<kFallible, absl::StatusOr<bool>, bool>, Context,
      Args...>;

  // Called for every file.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const FileVisitContext& ctx,
  //                      [const] FileDescriptorProto& descriptor)
  Callback<FileVisitContext, Ref<google::protobuf::FileDescriptorProto>>
      on_file;

  // Mutable flavors only: Called for every definition. If it returns true, the
  // definition is removed and neither itself nor its children are visited by
  // the callbacks below. The paths (see DescriptorVisitContext::path) of
  // subsequent definitions refer to the indices after removal.
  //
  // The caller is responsible for keeping the descriptors consistent, e.g.,
  // removing a oneof invalidates the oneof indices of fields, and removing a
  // map entry message without its map field leads to an invalid descriptor.
  // Similarly, FileDescriptorProto.source_code_info is not updated, i.e., after
  // a removal, the paths of subsequently visited definitions no longer match
  // it.
  //
  // Callback type depending on flavor:
  //   bool/absl::StatusOr<bool> (const DescriptorVisitContext& ctx)
  std::conditional_t<kMutable, PredicateCallback<DescriptorVisitContext>,
                     Unavailable>
      remove_definition_if;

  // Called for every definition.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const DescriptorVisitContext& ctx)
  Callback<DescriptorVisitContext> on_definition;

  // Called for every message, including map entry messages (see
  // MessageOptions.map_entry).
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const MessageVisitContext& ctx,
  //                      [const] DescriptorProto& descriptor)
  Callback<MessageVisitContext, Ref<google::protobuf::DescriptorProto>>
      on_message;

  // Called for every message field (not for extensions).
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const FieldVisitContext& ctx,
  //                      [const] FieldDescriptorProto& descriptor)
  Callback<FieldVisitContext, Ref<google::protobuf::FieldDescriptorProto>>
      on_field;

  // Called for every oneof.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const OneofVisitContext& ctx,
  //                      [const] OneofDescriptorProto& descriptor)
  Callback<OneofVisitContext, Ref<google::protobuf::OneofDescriptorProto>>
      on_oneof;

  // Called for every enum.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const EnumVisitContext& ctx,
  //                      [const] EnumDescriptorProto& descriptor)
  Callback<EnumVisitContext, Ref<google::protobuf::EnumDescriptorProto>>
      on_enum;

  // Called for every enum value.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const EnumValueVisitContext& ctx,
  //                      [const] EnumValueDescriptorProto& descriptor)
  Callback<EnumValueVisitContext,
           Ref<google::protobuf::EnumValueDescriptorProto>>
      on_enum_value;

  // Called for every extension (top-level and nested).
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const ExtensionVisitContext& ctx,
  //                      [const] FieldDescriptorProto& descriptor)
  Callback<ExtensionVisitContext, Ref<google::protobuf::FieldDescriptorProto>>
      on_extension;

  // Called for every service.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const ServiceVisitContext& ctx,
  //                      [const] ServiceDescriptorProto& descriptor)
  Callback<ServiceVisitContext, Ref<google::protobuf::ServiceDescriptorProto>>
      on_service;

  // Called for every method.
  //
  // Callback type depending on flavor:
  //   void/absl::Status (const MethodVisitContext& ctx,
  //                      [const] MethodDescriptorProto& descriptor)
  Callback<MethodVisitContext, Ref<google::protobuf::MethodDescriptorProto>>
      on_method;
};

}  // namespace internal_descriptor_proto_visitor

using DescriptorProtoCallbacks =
    internal_descriptor_proto_visitor::Callbacks</*kMutable=*/false,
                                                 /*kFallible=*/false>;
using MutableDescriptorProtoCallbacks =
    internal_descriptor_proto_visitor::Callbacks</*kMutable=*/true,
                                                 /*kFallible=*/false>;
using FallibleDescriptorProtoCallbacks =
    internal_descriptor_proto_visitor::Callbacks</*kMutable=*/false,
                                                 /*kFallible=*/true>;
using MutableFallibleDescriptorProtoCallbacks =
    internal_descriptor_proto_visitor::Callbacks</*kMutable=*/true,
                                                 /*kFallible=*/true>;

// Visits all definitions in the given FileDescriptorProto in pre-order.
//
// The children of a definition are visited in the order of their field numbers
// in the containing descriptor proto:
//  - For a file: messages (#4), enums (#5), services (#6) and finally
//    extensions (#7).
//  - For a message: fields (#2), nested messages (#3), nested enums (#4),
//    nested extensions (#6) and finally oneofs (#8).
//
// There are four different flavors supporting all combinations of:
//  - visiting a const or mutable FileDescriptorProto
//  - using infallible or fallible callbacks (returning void/bool or
//    absl::Status/absl::StatusOr<bool>), via Visit*() and TryVisit*()
//
// In the mutable flavors, callbacks may modify the visited descriptors. Note
// that renaming a definition (or the file's package) in a callback does not
// affect the scopes and names in the provided DescriptorVisitContext when
// visiting its children.
//
// Example 1:
//   std::vector<std::string> message_names;
//   VisitFileDescriptorProto(
//       file, {.on_message = [&](const MessageVisitContext& ctx,
//                             const google::protobuf::DescriptorProto&) {
//         message_names.emplace_back(ctx.full_name);
//       }});
//
// Example 2:
//   std::vector<std::string> type_names;
//   VisitFileDescriptorProto(
//       file, {.on_definition = [&](const DescriptorVisitContext& ctx) {
//         if (ctx.kind == DescriptorKind::kMessage ||
//             ctx.kind == DescriptorKind::kEnum) {
//           type_names.emplace_back(ctx.full_name);
//         }
//       }});
//
// Example 3:
//   INTR_RETURN_IF_ERROR(TryVisitFileDescriptorProto(
//       file, {.on_field = [&](const FieldVisitContext& ctx,
//                           const google::protobuf::FieldDescriptorProto&
//                           field) {
//         return CheckField(ctx.full_name, field);
//       }}));
void VisitFileDescriptorProto(const google::protobuf::FileDescriptorProto& file,
                              const DescriptorProtoCallbacks& callbacks);
void VisitFileDescriptorProto(google::protobuf::FileDescriptorProto& file,
                              const MutableDescriptorProtoCallbacks& callbacks);
absl::Status TryVisitFileDescriptorProto(
    const google::protobuf::FileDescriptorProto& file,
    const FallibleDescriptorProtoCallbacks& callbacks);
absl::Status TryVisitFileDescriptorProto(
    google::protobuf::FileDescriptorProto& file,
    const MutableFallibleDescriptorProtoCallbacks& callbacks);

// Like [Try]VisitFileDescriptorProto(), but visits all definitions in all
// files of the given FileDescriptorSet.
void VisitFileDescriptorSet(const google::protobuf::FileDescriptorSet& set,
                            const DescriptorProtoCallbacks& callbacks);
void VisitFileDescriptorSet(google::protobuf::FileDescriptorSet& set,
                            const MutableDescriptorProtoCallbacks& callbacks);
absl::Status TryVisitFileDescriptorSet(
    const google::protobuf::FileDescriptorSet& set,
    const FallibleDescriptorProtoCallbacks& callbacks);
absl::Status TryVisitFileDescriptorSet(
    google::protobuf::FileDescriptorSet& set,
    const MutableFallibleDescriptorProtoCallbacks& callbacks);

}  // namespace intrinsic

#endif  // INTRINSIC_UTIL_PROTO_DESCRIPTOR_PROTO_VISITOR_H_
