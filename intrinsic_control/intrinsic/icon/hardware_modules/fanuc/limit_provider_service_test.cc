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

#include "intrinsic/icon/hardware_modules/fanuc/limit_provider_service.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>

#include "absl/log/check.h"
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "grpcpp/channel.h"
#include "grpcpp/client_context.h"
#include "grpcpp/server_builder.h"
#include "grpcpp/support/channel_arguments.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/stream_motion/packets.h"
#include "intrinsic/icon/proto/limit_provider_service.grpc.pb.h"
#include "intrinsic/icon/proto/limit_provider_service.pb.h"
#include "intrinsic/kinematics/types/joint_limits.h"
#include "intrinsic/util/status/status_conversion_grpc.h"

namespace intrinsic::icon {

namespace {

using ::absl_testing::StatusIs;

constexpr double kMaxPayloadMassKg = 15.0;
constexpr double kMaxTcpSpeed = 3.0;

fanuc::stream_motion::Limits BuildTestLimits() {
  JointLimits max_payload_limits;
  CHECK_OK(max_payload_limits.SetSize(6));
  max_payload_limits.max_velocity.setConstant(1.0);
  max_payload_limits.max_acceleration.setConstant(2.0);
  max_payload_limits.max_jerk.setConstant(3.0);

  JointLimits zero_payload_limits;
  CHECK_OK(zero_payload_limits.SetSize(6));
  zero_payload_limits.max_velocity.setConstant(2.0);
  zero_payload_limits.max_acceleration.setConstant(3.0);
  zero_payload_limits.max_jerk.setConstant(4.0);
  fanuc::stream_motion::Limits limits;
  limits.max_tcp_speed = kMaxTcpSpeed;

  for (int i = 0; i < fanuc::stream_motion::kNumLimitValues; ++i) {
    JointLimits scaled_max_payload_limits = max_payload_limits;
    scaled_max_payload_limits.max_acceleration *=
        static_cast<double>(i + 1) / fanuc::stream_motion::kNumLimitValues;

    JointLimits scaled_zero_payload_limits = zero_payload_limits;
    scaled_zero_payload_limits.max_acceleration *=
        static_cast<double>(i + 1) / fanuc::stream_motion::kNumLimitValues;

    limits.max_payload_limits[i] = scaled_max_payload_limits;
    limits.zero_payload_limits[i] = scaled_zero_payload_limits;
  }
  return limits;
}

class LimitProviderServiceTest : public ::testing::Test {
  void SetUp() override {
    service_ = std::make_unique<LimitProviderService>(BuildTestLimits(),
                                                      kMaxPayloadMassKg);
    grpc::ServerBuilder builder;
    builder.RegisterService(service_.get());
    server_ = builder.BuildAndStart();
    std::shared_ptr<grpc::Channel> channel =
        server_->InProcessChannel(grpc::ChannelArguments());
    stub_ = intrinsic_proto::icon::LimitProviderService::NewStub(channel);
  }
  std::unique_ptr<LimitProviderService> service_;
  std::unique_ptr<grpc::Server> server_;

 protected:
  std::unique_ptr<intrinsic_proto::icon::LimitProviderService::Stub> stub_;
};

TEST_F(LimitProviderServiceTest, FixtureWorks) {}

TEST_F(LimitProviderServiceTest, GetDefaultLimits) {
  intrinsic_proto::icon::GetAllowedLimitsRequest request;
  intrinsic_proto::icon::GetAllowedLimitsResponse response;

  grpc::ClientContext context;
  ASSERT_OK(
      ToAbslStatus(stub_->GetAllowedLimits(&context, request, &response)));

  EXPECT_EQ(response.payload_mass_kg(), kMaxPayloadMassKg);
  EXPECT_EQ(response.max_tcp_speed(), kMaxTcpSpeed);
  // Only do a basic check for limits. The limit computation has a separate
  // test.
  EXPECT_EQ(response.system_limits().max_acceleration().values(0), 2.0 * 0.98);
}

TEST_F(LimitProviderServiceTest, GetZeroPayloadLimits) {
  intrinsic_proto::icon::GetAllowedLimitsRequest request;
  request.set_payload_mass_kg(0.0);
  intrinsic_proto::icon::GetAllowedLimitsResponse response;

  grpc::ClientContext context;
  ASSERT_OK(
      ToAbslStatus(stub_->GetAllowedLimits(&context, request, &response)));

  EXPECT_EQ(response.payload_mass_kg(), 0.0);
  EXPECT_EQ(response.max_tcp_speed(), kMaxTcpSpeed);
  // Only do a basic check for limits. The limit computation has a separate
  // test.
  EXPECT_EQ(response.system_limits().max_acceleration().values(0), 3.0 * 0.98);
}

TEST_F(LimitProviderServiceTest, GetCustomTcpSpeed) {
  intrinsic_proto::icon::GetAllowedLimitsRequest request;
  request.set_max_tcp_speed(kMaxTcpSpeed * 0.5);
  intrinsic_proto::icon::GetAllowedLimitsResponse response;

  grpc::ClientContext context;
  ASSERT_OK(
      ToAbslStatus(stub_->GetAllowedLimits(&context, request, &response)));

  EXPECT_EQ(response.payload_mass_kg(), kMaxPayloadMassKg);
  EXPECT_EQ(response.max_tcp_speed(), kMaxTcpSpeed * 0.5);
  // Only do a basic check for limits. The limit computation has a separate
  // test.
  EXPECT_EQ(response.system_limits().max_acceleration().values(0),
            0.5 * 2.0 * 0.98);
}

TEST_F(LimitProviderServiceTest, FailsForNegativePayloadMass) {
  intrinsic_proto::icon::GetAllowedLimitsRequest request;
  request.set_payload_mass_kg(-1.0);
  intrinsic_proto::icon::GetAllowedLimitsResponse response;

  grpc::ClientContext context;
  EXPECT_THAT(
      ToAbslStatus(stub_->GetAllowedLimits(&context, request, &response)),
      StatusIs(absl::StatusCode::kInvalidArgument));
}

}  // namespace

}  // namespace intrinsic::icon
