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

#include "intrinsic/platform/pubsub/fake_kvstore.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/cleanup/cleanup.h"
#include "absl/container/flat_hash_map.h"
#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "google/protobuf/any.pb.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/allocators/heap_buffer_allocator.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/buffer_factory.h"
#include "intrinsic_sdk/intrinsic/middleware/buffers/immutable_buffer.h"
#include "intrinsic/platform/pubsub/kvstore.h"
#include "intrinsic/platform/pubsub/pubsub_callbacks.h"
#include "intrinsic/platform/pubsub/subscription.h"
#include "intrinsic/platform/pubsub/topic_config.h"
#include "intrinsic/platform/pubsub/zenoh_subscription_data.h"
#include "intrinsic/platform/pubsub/zenoh_util/zenoh_helpers.h"
#include "intrinsic/util/status/status_macros.h"

namespace intrinsic {
namespace {

// Matches a single path segment pattern against a concrete path segment.
// In Zenoh key expressions:
// - `*` matches the entire segment.
// - `$*` matches zero or more characters within the segment (e.g. `foo$*bar`).
// - literal characters match exactly.
bool MatchesSegment(absl::string_view pattern, absl::string_view segment) {
  if (pattern == "*" || pattern == "$*") {
    return true;
  }
  if (!absl::StrContains(pattern, "$*")) {
    return pattern == segment;
  }
  std::vector<absl::string_view> sub_patterns = absl::StrSplit(pattern, "$*");

  // Segment must start with the prefix before the first $*
  if (!absl::StartsWith(segment, sub_patterns.front())) {
    return false;
  }
  segment.remove_prefix(sub_patterns.front().size());

  // Segment must end with the suffix after the last $*
  if (!absl::EndsWith(segment, sub_patterns.back())) {
    return false;
  }
  segment.remove_suffix(sub_patterns.back().size());

  // Match all intermediate sub-patterns greedily from left to right.
  for (size_t i = 1; i + 1 < sub_patterns.size(); ++i) {
    absl::string_view sub = sub_patterns[i];
    if (sub.empty()) {
      continue;
    }
    size_t pos = segment.find(sub);
    if (pos == absl::string_view::npos) {
      return false;
    }
    segment.remove_prefix(pos + sub.size());
  }

  return true;
}

// Recursive segment matcher that handles `**` (matching zero or more segments).
bool MatchesSegments(const std::vector<absl::string_view>& p_segs, size_t p_idx,
                     const std::vector<absl::string_view>& k_segs,
                     size_t k_idx) {
  if (p_idx == p_segs.size()) {
    return k_idx == k_segs.size();
  }

  if (p_segs[p_idx] == "**") {
    // `**` can match 0 to (k_segs.size() - k_idx) segments.
    for (size_t skip = 0; k_idx + skip <= k_segs.size(); ++skip) {
      if (MatchesSegments(p_segs, p_idx + 1, k_segs, k_idx + skip)) {
        return true;
      }
    }
    return false;
  }

  if (k_idx == k_segs.size()) {
    return false;
  }

  if (!MatchesSegment(p_segs[p_idx], k_segs[k_idx])) {
    return false;
  }

  return MatchesSegments(p_segs, p_idx + 1, k_segs, k_idx + 1);
}

// Returns whether two single-segment Zenoh patterns share at least one
// concrete segment (supporting `*` and `$*` on either side).
bool SegmentPatternsIntersect(absl::string_view a, absl::string_view b) {
  if (a == "*" || a == "$*" || b == "*" || b == "$*") {
    return true;
  }
  const bool a_has_wild = absl::StrContains(a, "$*");
  const bool b_has_wild = absl::StrContains(b, "$*");
  if (!a_has_wild && !b_has_wild) {
    return a == b;
  }
  if (!b_has_wild) {
    return MatchesSegment(a, b);
  }
  if (!a_has_wild) {
    return MatchesSegment(b, a);
  }
  // Both segments contain at least one `$*`. Any interior literals can be
  // satisfied in an arbitrarily long middle substring, so the two patterns
  // intersect iff their literal prefixes and suffixes are mutually compatible.
  const absl::string_view a_prefix = a.substr(0, a.find("$*"));
  const absl::string_view b_prefix = b.substr(0, b.find("$*"));
  const absl::string_view a_suffix = a.substr(a.rfind("$*") + 2);
  const absl::string_view b_suffix = b.substr(b.rfind("$*") + 2);
  const bool prefixes_compatible = absl::StartsWith(a_prefix, b_prefix) ||
                                   absl::StartsWith(b_prefix, a_prefix);
  const bool suffixes_compatible =
      absl::EndsWith(a_suffix, b_suffix) || absl::EndsWith(b_suffix, a_suffix);
  return prefixes_compatible && suffixes_compatible;
}

// Returns whether two Zenoh key expressions (split into `/` segments) share at
// least one concrete key, handling `*`, `$*`, and `**` on either side.
bool SegmentsIntersect(const std::vector<absl::string_view>& a_segs,
                       const std::vector<absl::string_view>& b_segs) {
  const size_t n = a_segs.size();
  const size_t m = b_segs.size();
  std::vector<bool> prev(m + 1, false);
  std::vector<bool> curr(m + 1, false);
  prev[0] = true;
  for (size_t j = 1; j <= m && b_segs[j - 1] == "**"; ++j) {
    prev[j] = true;
  }
  for (size_t i = 1; i <= n; ++i) {
    curr.assign(m + 1, false);
    if (a_segs[i - 1] == "**") {
      curr[0] = prev[0];
    }
    for (size_t j = 1; j <= m; ++j) {
      if (a_segs[i - 1] == "**" || b_segs[j - 1] == "**") {
        // `**` can match zero segments (advance its own side) or consume one
        // segment from the other side while remaining active.
        curr[j] = prev[j] || curr[j - 1];
      } else {
        curr[j] = prev[j - 1] &&
                  SegmentPatternsIntersect(a_segs[i - 1], b_segs[j - 1]);
      }
    }
    prev.swap(curr);
  }
  return prev[m];
}

}  // namespace

FakeKeyValueStore::FakeKeyValueStore()
    : FakeKeyValueStore(/*prefix_override=*/std::nullopt) {}

FakeKeyValueStore::FakeKeyValueStore(std::optional<std::string> prefix_override)
    : KeyValueStore(std::move(prefix_override)),
      subscriptions_(std::make_shared<SubscriptionRegistry>()) {}

absl::Status FakeKeyValueStore::Set(absl::string_view key,
                                    const google::protobuf::Any& value) {
  INTR_RETURN_IF_ERROR(ValidZenohKey(key));

  {
    absl::MutexLock lock(&mutex_);
    store_[std::string(key)] = value;
  }

  NotifySubscribers(key, value);
  return absl::OkStatus();
}

absl::Status FakeKeyValueStore::SetWithVerification(
    absl::string_view key, const google::protobuf::Any& value,
    const SetWithVerificationOptions& options) {
  if (options.timeout <= absl::ZeroDuration()) {
    return absl::InvalidArgumentError(
        "SetWithVerificationOptions::timeout must be positive");
  }
  return Set(key, value);
}

absl::Status FakeKeyValueStore::SetRaw(absl::string_view key,
                                       ImmutableBuffer value) {
  if (!value.valid()) {
    return absl::InvalidArgumentError("Cannot set an invalid ImmutableBuffer");
  }
  INTR_RETURN_IF_ERROR(ValidZenohKey(key));
  // Preserve the 256-byte alignment contract of `GetRaw`, `GetAllRaw`, and
  // `CreateRawSubscription` when storing an unaligned `Slice()`.
  if (value.alignment() < ImmutableBuffer::kAlignment) {
    INTR_ASSIGN_OR_RETURN(value,
                          CopyToImmutableBuffer(value.data(), value.size()));
  }

  {
    absl::MutexLock lock(&mutex_);
    store_[std::string(key)] = value;
  }

  NotifySubscribers(key, value);
  return absl::OkStatus();
}

absl::Status FakeKeyValueStore::SetRawWithVerification(
    absl::string_view key, ImmutableBuffer value,
    const SetWithVerificationOptions& options) {
  if (options.timeout <= absl::ZeroDuration()) {
    return absl::InvalidArgumentError(
        "SetWithVerificationOptions::timeout must be positive");
  }
  return SetRaw(key, std::move(value));
}

absl::StatusOr<ImmutableBuffer> FakeKeyValueStore::GetRaw(
    absl::string_view key, absl::Duration timeout,
    const BufferAllocator& allocator) {
  INTR_ASSIGN_OR_RETURN(
      ImmutableBuffer stored,
      GetTyped<ImmutableBuffer>(key, timeout,
                                "' stores a Protobuf message, not raw bytes"));
  // Share the already-aligned in-memory buffer for the default allocator (just
  // like shared-memory zero-copy reads), while routing custom allocators
  // through `CopyToImmutableBuffer` so unit tests exercise pool stats and
  // allocation failures.
  if (&allocator == &HeapBufferAllocator::Instance()) {
    return stored;
  }
  return CopyToImmutableBuffer(stored.data(), stored.size(), allocator);
}

absl::StatusOr<KVQuery> FakeKeyValueStore::GetAll(absl::string_view key,
                                                  KeyValueCallback callback,
                                                  OnDoneCallback on_done) {
  return CollectMatches<google::protobuf::Any>(
      key, std::move(callback),
      [](const KeyValueCallback& cb, absl::string_view prefixed_key,
         const google::protobuf::Any& val) {
        cb(prefixed_key, std::make_unique<google::protobuf::Any>(val));
      },
      std::move(on_done));
}

absl::StatusOr<KVQuery> FakeKeyValueStore::GetAllRaw(
    absl::string_view keyexpr, RawKeyValueCallback callback,
    OnDoneCallback on_done, RawQueryErrorCallback /*on_error*/) {
  return CollectMatches<ImmutableBuffer>(
      keyexpr, std::move(callback),
      [](const RawKeyValueCallback& cb, absl::string_view prefixed_key,
         const ImmutableBuffer& val) { cb(prefixed_key, val); },
      std::move(on_done));
}

absl::Status FakeKeyValueStore::Delete(absl::string_view key) {
  INTR_RETURN_IF_ERROR(ValidZenohKeyexpr(key));

  {
    absl::MutexLock lock(mutex_);
    if (!absl::StrContains(key, '*')) {
      auto it = store_.find(key);
      if (it == store_.end()) {
        return absl::NotFoundError(absl::StrCat("Key not found: ", key));
      }
      store_.erase(it);
    } else {
      const std::vector<absl::string_view> pattern_segments =
          absl::StrSplit(key, '/');
      absl::erase_if(store_, [&](const auto& entry) {
        return MatchesSegments(pattern_segments, 0,
                               absl::StrSplit(entry.first, '/'), 0);
      });
    }
  }

  DispatchMatchingSubscriptions<DeletionCallback>(
      key,
      [](const SubscriptionRecord& record) -> const DeletionCallback* {
        return record.deletion_callback != nullptr ? &record.deletion_callback
                                                   : nullptr;
      },
      [](const DeletionCallback& callback, absl::string_view prefixed_key) {
        callback(prefixed_key);
      });

  return absl::OkStatus();
}

absl::StatusOr<Subscription> FakeKeyValueStore::CreateSubscription(
    absl::string_view key_expression, const TopicConfig& /*config*/,
    SubscriptionOkExpandedCallback<google::protobuf::Any> value_callback,
    DeletionCallback deletion_callback) const {
  return RegisterSubscription(key_expression, std::move(value_callback),
                              std::move(deletion_callback));
}

absl::StatusOr<Subscription> FakeKeyValueStore::CreateRawSubscription(
    absl::string_view key_expression, const TopicConfig& /*config*/,
    SubscriptionOkExpandedCallback<ImmutableBuffer> value_callback,
    DeletionCallback deletion_callback) const {
  return RegisterSubscription(key_expression, std::move(value_callback),
                              std::move(deletion_callback));
}

absl::StatusOr<google::protobuf::Any> FakeKeyValueStore::GetAny(
    absl::string_view key, absl::Duration timeout) {
  return GetTyped<google::protobuf::Any>(
      key, timeout, "' stores raw bytes, not a Protobuf message");
}

absl::StatusOr<std::vector<std::string>> FakeKeyValueStore::ExecuteList(
    absl::string_view keyexpr, absl::Duration timeout) {
  if (timeout < absl::ZeroDuration()) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  INTR_RETURN_IF_ERROR(ValidZenohKeyexpr(keyexpr));

  const std::vector<absl::string_view> pattern_segments =
      absl::StrSplit(keyexpr, '/');
  std::vector<std::string> keys;
  absl::MutexLock lock(&mutex_);
  for (const auto& [entry_key, unused_val] : store_) {
    std::string prefixed_key = absl::StrCat(key_prefix(), "/", entry_key);
    if (MatchesSegments(pattern_segments, 0, absl::StrSplit(prefixed_key, '/'),
                        0)) {
      keys.push_back(std::move(prefixed_key));
    }
  }
  return keys;
}

absl::StatusOr<KVQuery> FakeKeyValueStore::ExecuteGetAll(
    absl::string_view keyexpr, KeyValueCallback callback,
    OnDoneCallback on_done, std::optional<absl::Duration> timeout) {
  if (timeout.has_value() && *timeout < absl::ZeroDuration()) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  return GetAll(keyexpr, std::move(callback), std::move(on_done));
}

absl::StatusOr<KVQuery> FakeKeyValueStore::ExecuteGetAllRaw(
    absl::string_view keyexpr, RawKeyValueCallback callback,
    OnDoneCallback on_done, RawQueryErrorCallback on_error,
    std::optional<absl::Duration> timeout) {
  if (timeout.has_value() && *timeout < absl::ZeroDuration()) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  return GetAllRaw(keyexpr, std::move(callback), std::move(on_done),
                   std::move(on_error));
}

// Snapshots matching subscription IDs under the registry lock and invokes each
// stored callback in place outside the lock so callbacks preserve stateful
// functor captures and can safely perform non-blocking writes, deletes, create
// subscriptions, or unsubscribe other handles without lock inversion. Tracks
// active callbacks per (id, thread_id) to fail fast if a callback tries to
// Unsubscribe itself (which deadlocks real Zenoh).
template <typename CallbackT, typename ExtractCallbackFn,
          typename DispatchCallbackFn>
void FakeKeyValueStore::DispatchMatchingSubscriptions(
    absl::string_view key, ExtractCallbackFn extract_callback,
    DispatchCallbackFn dispatch_callback) const {
  std::shared_ptr<SubscriptionRegistry> registry = subscriptions_;
  std::vector<uint64_t> matching_ids;

  {
    absl::MutexLock lock(&registry->mutex);
    if (registry->subscriptions.empty()) {
      return;
    }
    const std::vector<absl::string_view> key_segments =
        absl::StrSplit(key, '/');
    for (const auto& [id, record] : registry->subscriptions) {
      if (extract_callback(*record) != nullptr &&
          SegmentsIntersect(absl::StrSplit(record->key_expression, '/'),
                            key_segments)) {
        matching_ids.push_back(id);
      }
    }
  }

  if (matching_ids.empty()) {
    return;
  }

  const std::string prefixed_key = absl::StrCat(key_prefix(), "/", key);
  const std::thread::id tid = std::this_thread::get_id();
  for (const uint64_t id : matching_ids) {
    const CallbackT* cb = nullptr;
    {
      absl::MutexLock lock(&registry->mutex);
      auto it = registry->subscriptions.find(id);
      cb = (it != registry->subscriptions.end()) ? extract_callback(*it->second)
                                                 : nullptr;
      if (cb == nullptr) {
        continue;
      }
      ++registry->active_callbacks[{id, tid}];
    }
    absl::Cleanup exit_callback = [&registry, id, tid]() {
      absl::MutexLock lock(&registry->mutex);
      auto it = registry->active_callbacks.find({id, tid});
      if (it != registry->active_callbacks.end() && --it->second == 0) {
        registry->active_callbacks.erase(it);
      }
    };
    // `cb` points inside the heap-allocated SubscriptionRecord owned by
    // `registry->subscriptions` (pinned by `registry`) or moved into `removed`
    // by `Unsubscribe()`, which blocks on `active_callbacks` before destroying
    // it outside `registry->mutex`.
    dispatch_callback(*cb, prefixed_key);
  }
}

template <typename T>
void FakeKeyValueStore::NotifySubscribers(absl::string_view key,
                                          const T& value) {
  // Notify matching subscriptions outside store mutex to prevent deadlocks.
  DispatchMatchingSubscriptions<SubscriptionOkExpandedCallback<T>>(
      key,
      [](const SubscriptionRecord& record)
          -> const SubscriptionOkExpandedCallback<T>* {
        const auto* cb =
            std::get_if<SubscriptionOkExpandedCallback<T>>(&record.callback);
        return (cb != nullptr && *cb != nullptr) ? cb : nullptr;
      },
      [&value](const SubscriptionOkExpandedCallback<T>& callback,
               absl::string_view prefixed_key) {
        callback(prefixed_key, value);
      });
}

template <typename T>
absl::StatusOr<T> FakeKeyValueStore::GetTyped(
    absl::string_view key, absl::Duration timeout,
    absl::string_view mismatch_error) {
  if (timeout < absl::ZeroDuration()) {
    return absl::InvalidArgumentError("Timeout must be zero or positive");
  }
  INTR_RETURN_IF_ERROR(ValidZenohKey(key));

  absl::MutexLock lock(&mutex_);
  auto it = store_.find(key);
  if (it == store_.end()) {
    return absl::NotFoundError(absl::StrCat("Key not found: ", key));
  }
  if (!std::holds_alternative<T>(it->second)) {
    return absl::InvalidArgumentError(
        absl::StrCat("Key '", key_prefix(), "/", key, mismatch_error));
  }
  return std::get<T>(it->second);
}

template <typename T, typename CallbackFn, typename EmitFn>
absl::StatusOr<KVQuery> FakeKeyValueStore::CollectMatches(
    absl::string_view keyexpr, CallbackFn callback, EmitFn emit,
    OnDoneCallback on_done) {
  INTR_RETURN_IF_ERROR(ValidZenohKeyexpr(keyexpr));

  const std::vector<absl::string_view> pattern_segments =
      absl::StrSplit(keyexpr, '/');
  std::vector<std::pair<std::string, T>> matches;
  {
    absl::MutexLock lock(&mutex_);
    for (const auto& [entry_key, entry_val] : store_) {
      if (std::holds_alternative<T>(entry_val) &&
          MatchesSegments(pattern_segments, 0, absl::StrSplit(entry_key, '/'),
                          0)) {
        matches.emplace_back(absl::StrCat(key_prefix(), "/", entry_key),
                             std::get<T>(entry_val));
      }
    }
  }

  if (callback != nullptr) {
    for (const auto& [prefixed_key, val] : matches) {
      emit(callback, prefixed_key, val);
    }
  }

  if (on_done) {
    on_done(absl::StrCat(key_prefix(), "/", keyexpr));
  }

  return KVQuery();
}

absl::StatusOr<Subscription> FakeKeyValueStore::RegisterSubscription(
    absl::string_view key_expression, SubscriptionValueCallback value_callback,
    DeletionCallback deletion_callback) const {
  INTR_RETURN_IF_ERROR(ValidZenohKeyexpr(key_expression));

  uint64_t id = 0;
  {
    absl::MutexLock lock(&subscriptions_->mutex);
    id = subscriptions_->next_id++;
    subscriptions_->subscriptions.emplace(
        id, std::make_unique<SubscriptionRecord>(SubscriptionRecord{
                .key_expression = std::string(key_expression),
                .callback = std::move(value_callback),
                .deletion_callback = std::move(deletion_callback),
            }));
  }

  std::string prefixed_name = absl::StrCat(key_prefix(), "/", key_expression);
  auto subscription_data = std::make_unique<SubscriptionData>();
  subscription_data->prefixed_name = prefixed_name;

  // Use a weak pointer to the registry so destroying FakeKeyValueStore
  // before Subscription will not cause a use-after-free on Unsubscribe.
  subscription_data->custom_unsubscribe =
      [weak_reg = std::weak_ptr<SubscriptionRegistry>(subscriptions_), id]() {
        auto reg = weak_reg.lock();
        if (reg == nullptr) {
          return;
        }
        // Keep the removed record alive across `Await` and destroy it after
        // unlocking `reg->mutex` so in-flight dispatches can keep calling
        // `*cb` safely and captured destructors run outside the lock.
        std::unique_ptr<SubscriptionRecord> removed;
        {
          absl::MutexLock lock(&reg->mutex);
          CHECK(
              !reg->active_callbacks.contains({id, std::this_thread::get_id()}))
              << "Cannot Unsubscribe or destroy a Subscription from inside "
                 "its own callback (deadlocks real Zenoh subscriptions)";
          if (auto it = reg->subscriptions.find(id);
              it != reg->subscriptions.end()) {
            removed = std::move(it->second);
            reg->subscriptions.erase(it);
          }
          auto no_active_for_id =
              [&reg, id]() ABSL_SHARED_LOCKS_REQUIRED(reg->mutex) {
                for (const auto& [key, count] : reg->active_callbacks) {
                  if (key.first == id && count > 0) {
                    return false;
                  }
                }
                return true;
              };
          reg->mutex.Await(absl::Condition(&no_active_for_id));
        }
      };

  return Subscription(prefixed_name, std::move(subscription_data));
}

}  // namespace intrinsic
