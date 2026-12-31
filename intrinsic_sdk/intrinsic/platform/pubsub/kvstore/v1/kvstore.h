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

#ifndef INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KVSTORE_H_
#define INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KVSTORE_H_

#include <concepts>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/container/flat_hash_map.h"
#include "absl/functional/function_ref.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "google/protobuf/message.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/mutable_buffer.h"
#include "intrinsic/platform/pubsub/storage_location.pb.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
class PubSub;
}  // namespace intrinsic

namespace intrinsic::kvstore::v1 {

inline constexpr absl::Duration kDefaultGetTimeout = absl::Seconds(10);
inline constexpr absl::Duration kDefaultVerificationTimeout = absl::Seconds(30);

class KeyValueStore;
class Subscription;
class Target;

namespace internal {

class StoreBackend;
class SubscriptionHandle;

struct WriteVerificationAccess;

absl::StatusOr<std::string> ResolveTargetPrefix(
    const Target& target,
    absl::FunctionRef<absl::StatusOr<std::string>()> resolve_workcell);

KeyValueStore MakeKeyValueStore(std::shared_ptr<StoreBackend> backend);
Subscription MakeSubscription(std::string key_expr,
                              std::unique_ptr<SubscriptionHandle> handle);

template <typename T>
concept ConcreteProtoMessage =
    std::same_as<T, std::remove_cvref_t<T>> &&
    std::derived_from<T, google::protobuf::Message> &&
    std::default_initializable<T>;

template <typename T>
concept NonAnyConcreteProtoMessage =
    ConcreteProtoMessage<T> && !std::same_as<T, google::protobuf::Any>;

}  // namespace internal

// == Target selection =========================================================

// Immutable store target specifying which backing KVStore bucket a handle
// binds to. Construct via the free helpers (`Local()`, `WorkcellReplicated()`,
// `GlobalReplicated()`, `Custom(...)`, `FromStoreName(...)`); validation
// happens once in `Open()`.
class Target {
 public:
  // Defaults to the workcell-local store (`Local()`).
  Target() = default;

 private:
  struct LocalSpec {};
  struct WorkcellReplicatedSpec {
    std::optional<std::string> workcell_name;
  };
  struct GlobalReplicatedSpec {};
  struct CustomSpec {
    std::string prefix;
  };
  struct StoreNameSpec {
    std::string store_name;
  };

  using Spec = std::variant<LocalSpec, WorkcellReplicatedSpec,
                            GlobalReplicatedSpec, CustomSpec, StoreNameSpec>;

  explicit Target(Spec spec) : spec_(std::move(spec)) {}

  const Spec& spec() const ABSL_ATTRIBUTE_LIFETIME_BOUND { return spec_; }

  friend absl::StatusOr<std::string> internal::ResolveTargetPrefix(
      const Target& target,
      absl::FunctionRef<absl::StatusOr<std::string>()> resolve_workcell);
  friend Target Local();
  friend Target WorkcellReplicated();
  friend Target WorkcellReplicated(absl::string_view workcell_name);
  friend Target GlobalReplicated();
  friend Target Custom(absl::string_view prefix);
  friend Target FromStoreName(absl::string_view store_name);

  Spec spec_ = LocalSpec{};
};

// Targets the default workcell-local store ("kv_store").
inline Target Local() { return Target(Target::LocalSpec{}); }

// Targets the cloud-replicated store for the current workcell
// ("kv_store_repl/<workcell>"), resolving the workcell name in `Open()`.
inline Target WorkcellReplicated() {
  return Target(Target::WorkcellReplicatedSpec{std::nullopt});
}

// Targets the cloud-replicated store for an explicit workcell name
// ("kv_store_repl/<workcell_name>").
inline Target WorkcellReplicated(absl::string_view workcell_name) {
  return Target(Target::WorkcellReplicatedSpec{std::string(workcell_name)});
}

// Targets the organization-wide cloud-replicated store
// ("kv_store_repl/global").
inline Target GlobalReplicated() {
  return Target(Target::GlobalReplicatedSpec{});
}

// Targets a custom configured Zenoh storage prefix (e.g. "capture_results").
// Built-in and transport-reserved prefixes ("kv_store", "kv_store_repl",
// "in", "interipc_ps") are rejected in `Open()`.
inline Target Custom(absl::string_view prefix) {
  return Target(Target::CustomSpec{std::string(prefix)});
}

// Parses a runtime `StorageLocation::store()` string in `Open()`:
// - "" or "kv_store" -> Local()
// - "kv_store_repl/global" -> GlobalReplicated()
// - "kv_store_repl/<cell>" -> WorkcellReplicated(<cell>)
// - Any other valid prefix -> Custom(<prefix>)
// Rejects bare "kv_store_repl", multi-segment replicated paths, or trailing
// slashes.
inline Target FromStoreName(absl::string_view store_name) {
  return Target(Target::StoreNameSpec{std::string(store_name)});
}

// == Operation options and callbacks ==========================================

// Option structs are aggregates; append new fields and never reorder, rename,
// or remove existing fields (preserves C++20 designated-initializer order and
// layout).

// Store-wide options for `Open()`.
struct OpenOptions {
  // Bounds workcell-name discovery polling when opening `WorkcellReplicated()`
  // without an explicit workcell name. Must be positive for every target
  // (checked in `Open()`); only consulted by `WorkcellReplicated()` without an
  // explicit name (not a per-operation read timeout).
  absl::Duration workcell_lookup_timeout = kDefaultGetTimeout;

  bool operator==(const OpenOptions&) const = default;
};

// Write acknowledgement policy for `SetProto()` and `SetRaw()`.
// Verified modes require a positive `timeout` (`> absl::ZeroDuration()`; read
// timeouts accept zero), validated in `SetProto()` and `SetRaw()`: non-positive
// returns `InvalidArgumentError`, read-back timeout returns
// `DeadlineExceededError`, and `HighConsistency()` conflict returns
// `AbortedError`. Default construction is private so `WriteVerification{}` is
// rejected; construct via `Unverified()`, `FirstReply(...)`, or
// `HighConsistency(...)`.
class WriteVerification {
 public:
  // Fire-and-forget write without read-back verification.
  static WriteVerification Unverified() { return WriteVerification(); }

  // Blocks until any reply with matching encoding is read back.
  static WriteVerification FirstReply(
      absl::Duration timeout = kDefaultVerificationTimeout) {
    return WriteVerification(AckMode::kFirstReply, timeout);
  }

  // Blocks until read-back bytes match the written payload and aborts on
  // concurrent conflicting writes.
  static WriteVerification HighConsistency(
      absl::Duration timeout = kDefaultVerificationTimeout) {
    return WriteVerification(AckMode::kHighConsistency, timeout);
  }

  bool IsVerified() const { return ack_mode_ != AckMode::kNone; }

  bool operator==(const WriteVerification&) const = default;

 private:
  enum class AckMode {
    kNone,
    kFirstReply,
    kHighConsistency,
  };

  WriteVerification() = default;
  WriteVerification(AckMode ack_mode, absl::Duration verification_timeout)
      : ack_mode_(ack_mode), verification_timeout_(verification_timeout) {}

  friend struct internal::WriteVerificationAccess;

  AckMode ack_mode_ = AckMode::kNone;
  absl::Duration verification_timeout_ = absl::ZeroDuration();
};

// Per-operation write options for `SetProto()` and `SetRaw()`.
// Intentionally non-`constexpr` so future non-literal fields stay
// source-compatible.
struct SetOptions {
  WriteVerification verification = WriteVerification::Unverified();

  bool operator==(const SetOptions&) const = default;
};

// Per-operation read options for `GetProto()` and `GetRaw()`.
struct GetOptions {
  absl::Duration timeout = kDefaultGetTimeout;

  bool operator==(const GetOptions&) const = default;
};

// Per-operation query options for `GetAllProto()` and `GetAllRaw()`.
struct GetAllOptions {
  absl::Duration timeout = kDefaultGetTimeout;

  bool operator==(const GetAllOptions&) const = default;
};

// Per-operation query options for `ListKeys()`.
struct ListOptions {
  absl::Duration timeout = kDefaultGetTimeout;

  bool operator==(const ListOptions&) const = default;
};

// Per-operation options for exact-key `Delete()`.
struct DeleteOptions {
  bool operator==(const DeleteOptions&) const = default;
};

// Per-operation options for wildcard `DeleteMatching()`.
struct DeleteMatchingOptions {
  bool operator==(const DeleteMatchingOptions&) const = default;
};

template <typename T>
using ValueCallback =
    std::function<void(absl::string_view key, const T& value)>;

using RawValueCallback =
    std::function<void(absl::string_view key, ImmutableBuffer value)>;

using DeletionCallback = std::function<void(absl::string_view key)>;

using SubscriptionErrorCallback =
    std::function<void(absl::string_view key, absl::Status error)>;

// Per-operation options for `CreateProtoSubscription<google::protobuf::Any>()`
// and `CreateRawSubscription()`.
struct SubscriptionOptions {
  // Invoked when any matching key is deleted, regardless of whether the deleted
  // entry held a Protobuf or raw-byte payload.
  DeletionCallback on_delete = nullptr;
};

// Per-operation options for typed `CreateProtoSubscription<T>()`. Kept flat
// rather than inheriting from or nesting `SubscriptionOptions` so C++20
// designated initializers (`{.on_delete = ..., .on_error = ...}`) work
// directly; keep shared fields in sync with `SubscriptionOptions`.
struct TypedSubscriptionOptions {
  // Invoked when any matching key is deleted, regardless of whether the deleted
  // entry held a Protobuf or raw-byte payload.
  DeletionCallback on_delete = nullptr;
  // Invoked when an incoming Protobuf `Any` fails to unpack into `T`. If left
  // null, mismatches are logged with rate limiting instead of silently dropped.
  SubscriptionErrorCallback on_error = nullptr;
};

namespace internal {

struct SplitSubscriptionOptions {
  SubscriptionOptions base;
  SubscriptionErrorCallback on_error;
};

// Splits flat `TypedSubscriptionOptions` into base `SubscriptionOptions` and
// `on_error`. Defined in `kvstore.cc` with structured-binding arity checks over
// both aggregates so adding a field without updating the forwarder fails to
// compile.
SplitSubscriptionOptions SplitTypedSubscriptionOptions(
    TypedSubscriptionOptions&& options);

}  // namespace internal

// == Subscription and client handles ==========================================

// Move-only, thread-compatible handle for a `kvstore/v1` subscription.
// Retains the underlying transport resources so a `Subscription` may safely
// outlive both `KeyValueStore` and `PubSub`. Callbacks run on middleware
// threads; `Unsubscribe()` and `~Subscription()` block until any in-flight
// callbacks on other threads return, guarantee no further callbacks are invoked
// after returning, and tolerate external teardown of a `Subscription` whose own
// callback owns its parent object. Concurrent calls to `Unsubscribe()`, move
// assignment, or destruction require external synchronization. Callbacks must
// not synchronously destroy, move-assign, or call `Unsubscribe()` on their own
// `Subscription`.
class Subscription {
 public:
  Subscription();
  ~Subscription();

  Subscription(const Subscription&) = delete;
  Subscription& operator=(const Subscription&) = delete;
  Subscription(Subscription&& other) noexcept;
  Subscription& operator=(Subscription&& other) noexcept;

  // Returns the unprefixed key expression this subscription was created with,
  // or `""` on a default-constructed or moved-from handle. Remains populated
  // after `Unsubscribe()` (unlike V0's `TopicName()`).
  absl::string_view KeyExpr() const ABSL_ATTRIBUTE_LIFETIME_BOUND {
    return key_expr_;
  }

  // Explicitly unsubscribes, drains in-flight callbacks, destroys stored
  // callbacks before returning (unlike V0's `Unsubscribe()`, which defers
  // callback destruction to `~Subscription()`), and releases transport
  // resources. Safe to call multiple times or on a default-constructed or
  // moved-from handle.
  void Unsubscribe();

 private:
  friend Subscription internal::MakeSubscription(
      std::string key_expr, std::unique_ptr<internal::SubscriptionHandle>);

  Subscription(std::string key_expr,
               std::unique_ptr<internal::SubscriptionHandle> handle);

  std::string key_expr_;
  std::unique_ptr<internal::SubscriptionHandle> handle_;
};

// Copyable, thread-safe handle bound to a single backing KVStore target.
// All input keys/key expressions and all returned/callback keys are unprefixed.
class KeyValueStore {
 public:
  KeyValueStore(const KeyValueStore&) = default;
  KeyValueStore& operator=(const KeyValueStore&) = default;
  KeyValueStore(KeyValueStore&&) noexcept = default;
  KeyValueStore& operator=(KeyValueStore&&) noexcept = default;
  ~KeyValueStore() = default;

  // Writes a Protobuf value to `key`. Defaults to fire-and-forget
  // (`WriteVerification::Unverified()`); pass
  // `{.verification = WriteVerification::FirstReply(...)}` or
  // `{.verification = WriteVerification::HighConsistency(...)}` for verified
  // writes. Rejects wildcards and reserved prefixes. See `WriteVerification`
  // for verified-write preconditions and errors.
  absl::Status SetProto(absl::string_view key,
                        const google::protobuf::Any& value,
                        const SetOptions& options = {}) const;
  absl::Status SetProto(absl::string_view key,
                        const google::protobuf::Message& value,
                        const SetOptions& options = {}) const;

  // Writes raw bytes to `key`. Defaults to fire-and-forget
  // (`WriteVerification::Unverified()`). Leaves `MutableBuffer` untouched if
  // validation fails before freezing. See `WriteVerification` for
  // verified-write preconditions and errors.
  absl::Status SetRaw(absl::string_view key, ImmutableBuffer value,
                      const SetOptions& options = {}) const;
  absl::Status SetRaw(absl::string_view key, MutableBuffer&& value,
                      const SetOptions& options = {}) const;
  absl::Status SetRaw(absl::string_view key, const MutableBuffer&,
                      const SetOptions& = {}) const = delete;

  // Reads and unpacks the Protobuf value stored at `key` (or returns the packed
  // `google::protobuf::Any` directly when `T` is `google::protobuf::Any`).
  // Returns `InvalidArgumentError` on type mismatch, wrong encoding, invalid
  // key, or negative timeout, `NotFoundError` if missing, or
  // `DeadlineExceededError` on timeout.
  template <typename T>
  absl::StatusOr<T> GetProto(absl::string_view key,
                             const GetOptions& options = {}) const
    requires internal::ConcreteProtoMessage<T>
  {
    INTR_ASSIGN_OR_RETURN(google::protobuf::Any any_value,
                          GetAny(key, options));
    if constexpr (std::same_as<T, google::protobuf::Any>) {
      return any_value;
    } else {
      T value;
      if (!any_value.UnpackTo(&value)) {
        return absl::InvalidArgumentError(
            absl::StrCat("Type mismatch for key '", key, "': expected ",
                         value.GetTypeName(), ", got ", any_value.type_url()));
      }
      return value;
    }
  }

  // Reads raw unparsed payload bytes stored at `key`.
  // `allocator` is borrowed only for the duration of this blocking call; the
  // returned `ImmutableBuffer` safely outlives it. The rvalue overload is
  // deleted so callers do not accidentally construct a fresh pool per read.
  // Returns `InvalidArgumentError` on invalid key, negative timeout, or non-raw
  // encoding; `NotFoundError` if missing; `DeadlineExceededError` on timeout;
  // `InternalError` on transport or payload read errors; or the allocator's
  // error status if buffer allocation fails.
  absl::StatusOr<ImmutableBuffer> GetRaw(absl::string_view key,
                                         const GetOptions& options = {}) const {
    return GetRaw(key, options, HeapBufferAllocator::Instance());
  }
  absl::StatusOr<ImmutableBuffer> GetRaw(
      absl::string_view key, const GetOptions& options,
      const BufferAllocator& allocator) const;
  absl::StatusOr<ImmutableBuffer> GetRaw(
      absl::string_view key, const GetOptions& options,
      const BufferAllocator&&) const = delete;

  // Synchronously queries all Protobuf entries matching `keyexpr`, returning a
  // map keyed by unprefixed keys. Entries whose stored bytes cannot be parsed
  // as `google.protobuf.Any` are skipped; inner payloads are not unpacked.
  // Returns `InvalidArgumentError` on invalid `keyexpr` or negative timeout, or
  // `DeadlineExceededError` on timeout (discarding any partial replies).
  absl::StatusOr<absl::flat_hash_map<std::string, google::protobuf::Any>>
  GetAllProto(absl::string_view keyexpr,
              const GetAllOptions& options = {}) const;

  // Synchronously queries all raw-byte entries matching `keyexpr`, returning a
  // map keyed by unprefixed keys. Non-raw entries are skipped; allocation
  // failures fail the call. Returns `InvalidArgumentError` on invalid `keyexpr`
  // or negative timeout, or `DeadlineExceededError` on timeout (discarding any
  // partial replies).
  absl::StatusOr<absl::flat_hash_map<std::string, ImmutableBuffer>> GetAllRaw(
      absl::string_view keyexpr, const GetAllOptions& options = {}) const;

  // Lists all live keys (Protobuf and raw) matching the explicit unprefixed
  // `keyexpr` (pass "**" explicitly if a full-store scan is required). Returned
  // keys are unprefixed and deduplicated; order is unspecified. Returns
  // `InvalidArgumentError` on invalid `keyexpr` or negative timeout, or
  // `DeadlineExceededError` on timeout (discarding any partial replies).
  absl::StatusOr<std::vector<std::string>> ListKeys(
      absl::string_view keyexpr, const ListOptions& options = {}) const;

  // Fire-and-forget exact-key deletion. Rejects wildcards and reserved
  // prefixes; idempotent when the key does not exist.
  absl::Status Delete(absl::string_view key,
                      const DeleteOptions& options = {}) const;

  // Fire-and-forget wildcard deletion matching `keyexpr` (e.g.
  // "calibration/sessions/**" or "**").
  absl::Status DeleteMatching(absl::string_view keyexpr,
                              const DeleteMatchingOptions& options = {}) const;

  // Subscribes to typed Protobuf updates matching `key_expression`. Incoming
  // callbacks receive unprefixed keys. Updates with non-Protobuf encodings are
  // silently ignored; parse errors inside V0 are logged and skipped; unpack
  // type mismatches invoke `options.on_error` (or log with rate limiting if
  // unset). `options.on_delete` fires for any matching key deletion regardless
  // of payload encoding.
  template <typename T>
  absl::StatusOr<Subscription> CreateProtoSubscription(
      absl::string_view key_expression,
      std::type_identity_t<ValueCallback<T>> value_callback,
      TypedSubscriptionOptions options = {}) const
    requires internal::NonAnyConcreteProtoMessage<T>
  {
    if (value_callback == nullptr) {
      return absl::InvalidArgumentError(
          "CreateProtoSubscription requires a non-null value_callback");
    }
    internal::SplitSubscriptionOptions split =
        internal::SplitTypedSubscriptionOptions(std::move(options));
    auto unwrap_callback =
        [cb = std::move(value_callback), on_error = std::move(split.on_error)](
            absl::string_view key, const google::protobuf::Any& wrapped) {
          T payload;
          if (!wrapped.UnpackTo(&payload)) {
            absl::Status err = absl::InvalidArgumentError(absl::StrCat(
                "Type mismatch for key '", key, "': expected ",
                payload.GetTypeName(), ", got ", wrapped.type_url()));
            if (on_error != nullptr) {
              on_error(key, std::move(err));
            } else {
              LOG_EVERY_N_SEC(ERROR, 10)
                  << "KVStore subscription unpack mismatch: " << err;
            }
            return;
          }
          cb(key, payload);
        };
    return CreateAnySubscriptionImpl(key_expression, std::move(unwrap_callback),
                                     std::move(split.base));
  }

  // Subscribes to `google::protobuf::Any` updates matching `key_expression`
  // without unpacking. Incoming callbacks receive unprefixed keys. Updates with
  // non-Protobuf encodings are silently ignored; `options.on_delete` fires for
  // any matching key deletion regardless of payload encoding.
  template <typename T>
  absl::StatusOr<Subscription> CreateProtoSubscription(
      absl::string_view key_expression,
      std::type_identity_t<ValueCallback<T>> value_callback,
      SubscriptionOptions options = {}) const
    requires std::same_as<T, google::protobuf::Any>
  {
    if (value_callback == nullptr) {
      return absl::InvalidArgumentError(
          "CreateProtoSubscription requires a non-null value_callback");
    }
    return CreateAnySubscriptionImpl(key_expression, std::move(value_callback),
                                     std::move(options));
  }

  // Subscribes to raw-byte updates matching `key_expression`. Incoming
  // callbacks receive unprefixed keys. Updates with non-raw encodings are
  // silently ignored; allocation errors inside V0 are logged and skipped;
  // `options.on_delete` fires for any matching key deletion regardless of
  // payload encoding.
  absl::StatusOr<Subscription> CreateRawSubscription(
      absl::string_view key_expression, RawValueCallback value_callback,
      SubscriptionOptions options = {}) const;

  // Builds a `StorageLocation` proto carrying this handle's backing store name
  // and the validated unprefixed `key` for cross-service gRPC handoffs.
  absl::StatusOr<intrinsic_proto::kvstore::StorageLocation> MakeStorageLocation(
      absl::string_view key) const;

 private:
  friend KeyValueStore internal::MakeKeyValueStore(
      std::shared_ptr<internal::StoreBackend>);

  explicit KeyValueStore(std::shared_ptr<internal::StoreBackend> backend);

  absl::StatusOr<google::protobuf::Any> GetAny(absl::string_view key,
                                               const GetOptions& options) const;

  absl::StatusOr<Subscription> CreateAnySubscriptionImpl(
      absl::string_view key_expression,
      ValueCallback<google::protobuf::Any> value_callback,
      SubscriptionOptions options) const;

  std::shared_ptr<internal::StoreBackend> backend_;
};

// Opens a `KeyValueStore` handle backed by `pubsub` for `target` (defaults to
// `Local()`). Target validation and optional workcell-name lookup happen once
// here.
absl::StatusOr<KeyValueStore> Open(const PubSub& pubsub,
                                   const Target& target = Local(),
                                   const OpenOptions& options = {});

}  // namespace intrinsic::kvstore::v1

#endif  // INTRINSIC_PLATFORM_PUBSUB_KVSTORE_V1_KVSTORE_H_
