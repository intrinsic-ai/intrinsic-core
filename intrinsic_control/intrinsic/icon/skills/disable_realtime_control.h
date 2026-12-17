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

#ifndef INTRINSIC_ICON_SKILLS_DISABLE_REALTIME_CONTROL_H_
#define INTRINSIC_ICON_SKILLS_DISABLE_REALTIME_CONTROL_H_

#include <memory>
#include <utility>

#include "absl/base/nullability.h"
#include "absl/status/statusor.h"
#include "google/protobuf/message.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/skills/cc/skill_interface.h"
#include "intrinsic/skills/proto/footprint.pb.h"
#include "intrinsic/skills/proto/skill_service.pb.h"

namespace intrinsic {
namespace skills {

class DisableRealtimeControl : public SkillInterface {
 public:
  // Creates a DisableRealtimeControl skill
  static std::unique_ptr<SkillInterface> CreateSkill();

  DisableRealtimeControl();
  // Constructs the skill with a custom `channel_factory`, e.g., to inject an
  // `assets::dependencies::FakeChannelFactory` in tests.
  explicit DisableRealtimeControl(
      absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
          channel_factory);

  // Disallow copy- and move- construction and assignment
  DisableRealtimeControl(const DisableRealtimeControl&) = delete;
  DisableRealtimeControl& operator=(const DisableRealtimeControl&) = delete;

  ~DisableRealtimeControl() override = default;

  // Disables motion
  absl::StatusOr<intrinsic_proto::skills::Footprint> GetFootprint(
      const GetFootprintRequest& request,
      GetFootprintContext& context) const override;

  absl::StatusOr<std::unique_ptr<google::protobuf::Message>> Execute(
      const ExecuteRequest& request, ExecuteContext& context) override;

  absl::StatusOr<std::unique_ptr<::google::protobuf::Message>> Preview(
      const PreviewRequest& request, PreviewContext& context) override;

 private:
  // Factory used to create gRPC channels for resolved dependencies (ICON).
  // Shared across default-constructed skill instances (including those created
  // via `CreateSkill()`).
  absl_nonnull std::shared_ptr<assets::dependencies::ChannelFactory>
      channel_factory_;
};

}  // namespace skills
}  // namespace intrinsic

#endif  // INTRINSIC_ICON_SKILLS_DISABLE_REALTIME_CONTROL_H_
