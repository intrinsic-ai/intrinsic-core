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

#ifndef INTRINSIC_ICON_SKILLS_DIO_READ_INPUT_H_
#define INTRINSIC_ICON_SKILLS_DIO_READ_INPUT_H_

#include <memory>

#include "absl/status/statusor.h"
#include "google/protobuf/message.h"
#include "intrinsic/assets/dependencies/channel_factory.h"
#include "intrinsic/skills/cc/skill_interface.h"

namespace intrinsic::skills {

class DioReadInput final : public SkillInterface {
 public:
  static constexpr char kSkillName[] = "dio_read_input";

  static std::unique_ptr<SkillInterface> CreateSkill();

  DioReadInput();
  explicit DioReadInput(
      std::shared_ptr<assets::dependencies::ChannelFactory> channel_factory);
  ~DioReadInput() override = default;

  absl::StatusOr<intrinsic_proto::skills::Footprint> GetFootprint(
      const GetFootprintRequest& request,
      GetFootprintContext& context) const override;

  absl::StatusOr<std::unique_ptr<google::protobuf::Message>> Execute(
      const ExecuteRequest& request, ExecuteContext& context) override;

  // Preview always returns an empty result without checking the skill
  // parameters.
  absl::StatusOr<std::unique_ptr<::google::protobuf::Message>> Preview(
      const PreviewRequest& request, PreviewContext& context) override;

 private:
  // Factory used to create gRPC channels for resolved dependencies (ICON).
  // Shared across default-constructed skill instances (including those created
  // via `CreateSkill()`), and injectable in tests via
  // `assets::dependencies::FakeChannelFactory`.
  std::shared_ptr<assets::dependencies::ChannelFactory> channel_factory_;
};

}  // namespace intrinsic::skills

#endif  // INTRINSIC_ICON_SKILLS_DIO_READ_INPUT_H_
