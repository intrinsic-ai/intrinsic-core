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

#ifndef INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_HELPERS_H_
#define INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_HELPERS_H_

#include <string>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"

namespace intrinsic {

bool RunningUnderTest();

bool RunningInKubernetes();

// Returns OkStatus if the given keyexpr follows the Zenoh keyexpr format
// listed at https://zenoh.io/docs/manual/abstractions/.
//
// In short, a keyexpr is a non-empty valid UTF-8 string of `/`-delimited
// non-empty segments without NUL bytes, `?`, or `#`. Wildcards are only valid
// as complete `*` or `**` segments, or `$*` subsegment wildcards (bare `*` and
// `$` not forming `$*` are rejected).
//
// * can be used in between two namespaces like a/*/b to match all keys
// starting with a/ and ending with /b.
//
// $* can be used within a namespace like a/b$*/c to match all keys
// starting with a/b and ending with /c.
//
// ** can be used to match all keys like a/**/d matching a/d, a/b/c/d, or
// a/b/e/d.
absl::Status ValidZenohKeyexpr(absl::string_view keyexpr);

// Returns OkStatus if the given key follows the Zenoh key format
// listed at https://zenoh.io/docs/manual/abstractions/.
//
// In short, a key is a non-empty valid UTF-8 string of `/`-delimited non-empty
// segments excluding NUL bytes, `*`, `$`, `?`, and `#`.
absl::Status ValidZenohKey(absl::string_view key);

}  // namespace intrinsic

#endif  // INTRINSIC_PLATFORM_PUBSUB_ZENOH_UTIL_ZENOH_HELPERS_H_
