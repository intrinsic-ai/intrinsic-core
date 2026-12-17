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

#include "intrinsic/icon/hal/lib/fieldbus/async_device_request.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <utility>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/time/time.h"
#include "internal/testing.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_matchers.h"
#include "intrinsic/platform/common/buffers/rt_promise.h"

namespace intrinsic::fieldbus {

namespace {

using ::absl_testing::StatusIs;
using ::intrinsic::RealtimeFuture;
using ::intrinsic::RealtimePromise;
using ::intrinsic::icon::CancelledError;
using ::intrinsic::icon::DeadlineExceededError;
using ::intrinsic::icon::InvalidArgumentError;
using ::intrinsic::icon::OkStatus;
using ::intrinsic::icon::RealtimeStatus;

constexpr absl::Duration kWaitTimeout = absl::Milliseconds(100);

TEST(AsyncDeviceRequestTest,
     GetTypeReturnsNormalOperationOnDefaultConstructed) {
  AsyncDeviceRequest request;
  EXPECT_EQ(request.GetRequest().request_type, RequestType::kNormalOperation);
}

TEST(AsyncDeviceRequestTest, GetTypeReturnsRequestType) {
  for (RequestType request_type :
       {RequestType::kNormalOperation, RequestType::kEnableMotion,
        RequestType::kDisableMotion, RequestType::kClearFaults}) {
    // Using a default constructed promise is okay, as we won't be seeing any
    // value.
    RealtimePromise<RealtimeStatus> promise;

    AsyncDeviceRequest request({request_type}, std::move(promise));
    EXPECT_EQ(request.GetRequest().request_type, request_type);
  }
}

TEST(AsyncDeviceRequestTest, IsCancelledReturnsPromiseCancellationStatus) {
  RealtimeFuture<RealtimeStatus> future;

  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(auto promise, future.GetPromise());

  AsyncDeviceRequest request({RequestType::kEnableMotion}, std::move(promise));

  // The promise has not yet been cancelled, so the request is also not
  // cancelled.
  EXPECT_FALSE(request.IsCancelled());

  // Cancel the future.
  EXPECT_OK(future.Cancel());

  // Now the request is cancelled.
  EXPECT_TRUE(request.IsCancelled());
}

TEST(AsyncDeviceRequestTest, IsCancelledReturnsFalseOnDefaultConstructed) {
  AsyncDeviceRequest request;
  EXPECT_FALSE(request.IsCancelled());
}

TEST(AsyncDeviceRequestTest, SetResponseReturnsOkOnDefaultConstructed) {
  AsyncDeviceRequest request_a;
  EXPECT_OK(request_a.SetResponse(OkStatus()));

  AsyncDeviceRequest request_b;
  EXPECT_OK(request_b.SetResponse(InvalidArgumentError("")));
}

TEST(AsyncDeviceRequestTest, SetResponseReturnsOkAndForwardsProvidedStatus) {
  for (RealtimeStatus status :
       {OkStatus(), InvalidArgumentError(""), DeadlineExceededError(""),
        CancelledError("")}) {
    RealtimeFuture<RealtimeStatus> future;
    INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(auto promise, future.GetPromise());

    AsyncDeviceRequest request({RequestType::kNormalOperation},
                               std::move(promise));
    EXPECT_OK(request.SetResponse(status));

    // The future will now receive the provided `status`.
    ASSERT_OK_AND_ASSIGN(RealtimeStatus actual_status,
                         future.WaitForAndGet(kWaitTimeout));
    EXPECT_EQ(actual_status, status);
  }
}

TEST(AsyncDeviceRequestTest, SetResponseReturnsErrorOnCancelledPromise) {
  RealtimeFuture<RealtimeStatus> future;
  INTRINSIC_RT_ASSERT_OK_AND_ASSIGN(auto promise, future.GetPromise());

  AsyncDeviceRequest request({RequestType::kNormalOperation},
                             std::move(promise));

  // Cancel the future.
  EXPECT_OK(future.Cancel());

  // Setting the return status fails, since the promise has been cancelled.
  EXPECT_THAT(request.SetResponse(OkStatus()),
              StatusIs(absl::StatusCode::kCancelled));
}

TEST(AsyncDeviceRequestTest, SetResponseReturnsOkOnDefaultConstructedPromise) {
  AsyncDeviceRequest request({RequestType::kNormalOperation},
                             RealtimePromise<RealtimeStatus>());

  EXPECT_OK(request.SetResponse(OkStatus()));
}

}  // namespace
}  // namespace intrinsic::fieldbus
