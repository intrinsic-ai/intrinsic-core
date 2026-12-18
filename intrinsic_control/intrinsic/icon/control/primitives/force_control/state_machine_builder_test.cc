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

// Tests the construction of the ICON actions and reactions for the given
// state machine. Running the state machine is tested in
// intrinsic/skills/apps/icon2/apply_force_actions_test.cc
#include "intrinsic/icon/control/primitives/force_control/state_machine_builder.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "internal/testing.h"
#include "intrinsic/icon/actions/force_primitive.pb.h"
#include "intrinsic/icon/actions/force_primitive_info.h"
#include "intrinsic/icon/actions/tare_force_torque_sensor_info.h"
#include "intrinsic/icon/cc_client/session.h"
#include "intrinsic/icon/common/builtins.h"
#include "intrinsic/icon/control/primitives/force_control/proto/statemachine.pb.h"
#include "intrinsic/icon/equipment/force_control_settings.pb.h"
#include "intrinsic/util/proto/parse_text_proto.h"

namespace intrinsic::icon::force_primitive {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::intrinsic::ParseTextProtoOrDie;
using ::intrinsic_proto::icon::ForceControlSettings;
using ::intrinsic_proto::icon::actions::proto::TaskParams;
using ::testing::Combine;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::SizeIs;
using ::testing::TestParamInfo;
using ::testing::TestWithParam;
using ::testing::ValuesIn;

inline constexpr char kPositionPartName[] = "arm";
inline constexpr char kForceTorqueSensorPartName[] = "ft_sensor";

ForceControlSettings DefaultForceControlSettings(
    bool use_impedance_control = false) {
  ForceControlSettings settings = ParseTextProtoOrDie(R"pb(
    excessive_force_threshold: 10.0
    excessive_torque_threshold: 10.0
    virtual_translational_inertia: 1.0
    virtual_rotational_inertia: 1.0
    sensed_wrench_deadband { x: 1.0 y: 1.0 z: 1.0 rx: 1.0 ry: 1.0 rz: 1.0 }
  )pb");
  if (use_impedance_control) {
    settings.set_use_impedance_control(true);
  }
  return settings;
}

TaskParams DefaultTaskParams() {
  return ParseTextProtoOrDie(R"pb(
    environment_stiffness {
      default_contact_stiffness: CONTACT_STIFFNESS_MEDIUM
    }
    robot_tip_t_robot_tool {
      position { x: 0.0 y: 0.0 z: 0.2 }
      orientation { x: 0.0 y: 0.0 z: 0.0 w: 1.0 }
    }
    robot_base_t_task {
      position { x: 1.0 y: 2.0 z: 3.0 }
      orientation { x: 0.0 y: 0.0 z: 1.0 w: 0.0 }
    }
  )pb");
}

struct StateMachineBuilderTestParams {
  std::string test_name;
  intrinsic_proto::force::StateMachine state_machine;
  absl::Status expected_status = absl::OkStatus();
};

struct ControlModeTestParams {
  std::string test_name;
  bool use_impedance_control;
};

using StateMachineBuilderTest = TestWithParam<
    std::tuple<ControlModeTestParams, StateMachineBuilderTestParams>>;

TEST_P(StateMachineBuilderTest, BuildsExpectedActions) {
  const StateMachineBuilderTestParams& test_params = std::get<1>(GetParam());
  const ControlModeTestParams& control_mode_test_params =
      std::get<0>(GetParam());

  icon::ReactionHandle final_state_done;

  ASSERT_OK_AND_ASSIGN(
      StateMachineBuilderResult result,
      BuildStateMachine(
          test_params.state_machine,
          {.position_part_name = kPositionPartName,
           .force_torque_sensor_part_name = kForceTorqueSensorPartName,
           .task_params = DefaultTaskParams(),
           .force_control_settings = DefaultForceControlSettings(
               control_mode_test_params.use_impedance_control)},
          final_state_done));

  // The ActionDescriptor does not expose the reactions and action parameters
  // and this test only does some basic checks. A full test is done in
  // intrinsic/skills/apps/icon2/apply_force_actions_test.cc
  ASSERT_THAT(result.action_descriptors,
              SizeIs(test_params.state_machine.states_size() + 2));
  const ActionDescriptor& tare_action = result.action_descriptors[0];
  EXPECT_EQ(tare_action.Id().value(), 0);
  EXPECT_EQ(tare_action.ActionTypeName(),
            TareForceTorqueSensorInfo::kActionTypeName);

  const ActionDescriptor& stop_action = result.action_descriptors[1];
  EXPECT_EQ(stop_action.Id().value(), 1);
  EXPECT_EQ(stop_action.ActionTypeName(), kStopAction);

  for (int i = 2; i < result.action_descriptors.size(); ++i) {
    const ActionDescriptor& action = result.action_descriptors[i];
    EXPECT_EQ(action.Id().value(), i);
    EXPECT_EQ(action.ActionTypeName(), ForcePrimitiveInfo::kActionTypeName);
  }

  EXPECT_THAT(result.name_to_id,
              SizeIs(test_params.state_machine.states_size() + 2));
  EXPECT_THAT(result.GetActionId(kTareActionName),
              IsOkAndHolds(Eq(icon::ActionInstanceId(0))));
  EXPECT_THAT(result.GetActionId(kFinalStopActionName),
              IsOkAndHolds(Eq(icon::ActionInstanceId(1))));
}

INSTANTIATE_TEST_SUITE_P(
    StateMachineBuilderTests, StateMachineBuilderTest,
    Combine(ValuesIn<ControlModeTestParams>({
                {
                    .test_name = "admittance_control",
                    .use_impedance_control = false,
                },
                {
                    .test_name = "impedance_control",
                    .use_impedance_control = true,
                },
            }),
            ValuesIn<StateMachineBuilderTestParams>({
                {
                    .test_name = "one_state",
                    .state_machine = ParseTextProtoOrDie(R"pb(
                      states {
                        name: "first_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_final_state: {}
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      start_state: "first_state"
                    )pb"),
                },
                {
                    .test_name = "two_states",
                    .state_machine = ParseTextProtoOrDie(R"pb(
                      states {
                        name: "first_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_state: "second_state"
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      states {
                        name: "second_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_final_state: {}
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      start_state: "first_state"
                    )pb"),
                },
                {
                    .test_name = "two_states_wrong_order",
                    .state_machine = ParseTextProtoOrDie(R"pb(

                      states {
                        name: "second_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_final_state: {}
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      states {
                        name: "first_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_state: "second_state"
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      start_state: "first_state"
                    )pb"),
                },
                {
                    .test_name = "two_states_with_branch",
                    .state_machine = ParseTextProtoOrDie(R"pb(
                      states {
                        name: "first_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_final_state: {}
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                        transitions {
                          to_state: "second_state"
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: LESS_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      states {
                        name: "second_state"
                        force_primitive {
                          make_contact {
                            motion_direction { axis: Z }
                            max_contact_force: 10.0
                          }
                        }
                        transitions {
                          to_final_state: {}
                          condition: {
                            icon_condition {
                              comparison: {
                                state_variable_name: "intrinsic.sensed_force"
                                operation: GREATER_THAN
                                double_value: 10.0
                              }
                            }
                          }
                        }
                      }
                      start_state: "first_state"
                    )pb"),
                },
            })),
    [](const TestParamInfo<StateMachineBuilderTest::ParamType>& info) {
      return absl::StrCat(std::get<0>(info.param).test_name, "_",
                          std::get<1>(info.param).test_name);
    });

using StateMachineBuilderErrorsTest =
    TestWithParam<StateMachineBuilderTestParams>;

TEST_P(StateMachineBuilderErrorsTest, ReturnsExpectedError) {
  const StateMachineBuilderTestParams& test_params = GetParam();

  icon::ReactionHandle final_state_done;

  EXPECT_THAT(BuildStateMachine(
                  test_params.state_machine,
                  {.position_part_name = kPositionPartName,
                   .force_torque_sensor_part_name = kForceTorqueSensorPartName,
                   .task_params = DefaultTaskParams(),
                   .force_control_settings = DefaultForceControlSettings()},
                  final_state_done),
              StatusIs(test_params.expected_status.code(),
                       HasSubstr(test_params.expected_status.message())));
}

INSTANTIATE_TEST_SUITE_P(
    StateMachineBuilderErrorsTests, StateMachineBuilderErrorsTest,
    ValuesIn<StateMachineBuilderTestParams>(
        {{
             .test_name = "missing_start_state_definition",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   to_final_state: {}
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }
                     }
                   }
                 }
               }
             )pb"),
             .expected_status =
                 absl::InvalidArgumentError("Start state not set."),
         },
         {
             .test_name = "not_defined_start_state",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   to_final_state: {}
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }
                     }
                   }
                 }
               }
               start_state: "missing_state"
             )pb"),
             .expected_status = absl::InvalidArgumentError(
                 "Start state 'missing_state' not found. "
                 "Available states: first_state"),
         },
         {
             .test_name = "undefined_state_in_transition",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   to_state: "missing_state"
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }
                     }
                   }
                 }
               }
               start_state: "first_state"
             )pb"),
             .expected_status = absl::InvalidArgumentError(
                 "Cannot transition from 'first_state' to "
                 "'missing_state' as the latter is not defined."),
         },
         {
             .test_name = "two_states_with_same_name",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   to_final_state: {}
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }

                     }
                   }
                 }
               }
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   to_final_state: {}
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }
                     }
                   }
                 }
               }
               start_state: "first_state"
             )pb"),
             .expected_status = absl::InvalidArgumentError(
                 "State 'first_state' is defined twice."),
         },
         {
             .test_name = "missing_transition_destination",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "first_state"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
                 transitions {
                   condition: {
                     icon_condition {
                       comparison: {
                         state_variable_name: "intrinsic.sensed_force"
                         operation: GREATER_THAN
                         double_value: 10.0
                       }
                     }
                   }
                 }
               }
               start_state: "first_state"
             )pb"),
             .expected_status = absl::InvalidArgumentError(
                 "Transition from 'first_state' has no destination."),
         },
         {
             .test_name = "user_final_stop_action",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "icon.final_stop"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
               }
               start_state: "icon.final_stop"
             )pb"),
             .expected_status = absl::AlreadyExistsError(
                 "The state name 'icon.final_stop' is reserved, do not use it "
                 "for custom states."),
         },
         {
             .test_name = "user_tare_action",
             .state_machine = ParseTextProtoOrDie(R"pb(
               states {
                 name: "icon.tare"
                 force_primitive {
                   make_contact {
                     motion_direction { axis: Z }
                     max_contact_force: 10.0
                   }
                 }
               }
               start_state: "icon.tare"
             )pb"),
             .expected_status = absl::AlreadyExistsError(
                 "The state name 'icon.tare' is reserved, do not use it for "
                 "custom states."),
         }}),
    [](const TestParamInfo<StateMachineBuilderErrorsTest::ParamType>& info) {
      return info.param.test_name;
    });

struct ExecutionErrorTestParams {
  std::string test_name;
  uint32_t error_code;
  std::string expected_error_message;
};

using ExecutionErrorTest = TestWithParam<ExecutionErrorTestParams>;

TEST_P(ExecutionErrorTest, ReturnsExpectedError) {
  const ExecutionErrorTestParams& test_params = GetParam();

  ExecutionError error("my_state", "my_error");
  EXPECT_THAT(error.SetErrorCode(test_params.error_code),
              StatusIs(absl::StatusCode::kInvalidArgument,
                       HasSubstr(test_params.expected_error_message)));
}

INSTANTIATE_TEST_SUITE_P(
    ExecutionErrorTests, ExecutionErrorTest,
    ValuesIn<ExecutionErrorTestParams>({
        {
            .test_name = "error_code_too_low",
            .error_code = 10099,
            .expected_error_message = "Error code 10099 is not between 10100 "
                                      "and 10110.",
        },
        {
            .test_name = "error_code_too_high",
            .error_code = 10111,
            .expected_error_message = "Error code 10111 is not between 10100 "
                                      "and 10110.",
        },
    }),
    [](const TestParamInfo<ExecutionErrorTest::ParamType>& info) {
      return info.param.test_name;
    });

TEST(ExecutionErrorTest, SetsErrorCode) {
  ExecutionError error("my_state", "my_error");

  EXPECT_EQ(error.error_code(), std::nullopt);
  EXPECT_EQ(error.state_name(), "my_state");
  EXPECT_EQ(error.error_message(), "my_error");

  EXPECT_OK(error.SetErrorCode(10100));

  EXPECT_EQ(error.error_code(), 10100);
}

TEST(ExecutionErrorTest, SetsInstabilityDetectedErrorCode) {
  ExecutionError error("my_state", "my_error");

  EXPECT_EQ(error.error_code(), std::nullopt);
  EXPECT_EQ(error.state_name(), "my_state");
  EXPECT_EQ(error.error_message(), "my_error");

  error.SetInstabilityDetectedErrorCode();

  EXPECT_EQ(error.error_code(), ExecutionError::kInstabilityDetectedErrorCode);
}

TEST(StateMachineBuilderResultTest, GetActionId) {
  intrinsic_proto::force::StateMachine state_machine = ParseTextProtoOrDie(R"pb(
    states {
      name: "first_state"
      force_primitive {
        make_contact {
          motion_direction { axis: Z }
          max_contact_force: 10.0
        }
      }
      transitions {
        to_final_state: {}
        condition: {
          icon_condition {
            comparison: {
              state_variable_name: "intrinsic.sensed_force"
              operation: GREATER_THAN
              double_value: 10.0
            }
          }
        }
      }
    }
    start_state: "first_state"
  )pb");

  icon::ReactionHandle final_state_done;

  ASSERT_OK_AND_ASSIGN(
      StateMachineBuilderResult result,
      BuildStateMachine(
          state_machine,
          {.position_part_name = kPositionPartName,
           .force_torque_sensor_part_name = kForceTorqueSensorPartName,
           .task_params = DefaultTaskParams(),
           .force_control_settings = DefaultForceControlSettings()},
          final_state_done));

  ASSERT_OK_AND_ASSIGN(ActionInstanceId first_state_id,
                       result.GetActionId("first_state"));
  EXPECT_EQ(first_state_id.value(), 2);

  EXPECT_THAT(result.GetActionId("non_existent_state"),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Action 'non_existent_state' not found")));
}

TEST(StateMachineBuilderResultTest, GetActionDescriptor) {
  intrinsic_proto::force::StateMachine state_machine = ParseTextProtoOrDie(R"pb(
    states {
      name: "first_state"
      force_primitive {
        make_contact {
          motion_direction { axis: Z }
          max_contact_force: 10.0
        }
      }
      transitions {
        to_final_state: {}
        condition: {
          icon_condition {
            comparison: {
              state_variable_name: "intrinsic.sensed_force"
              operation: GREATER_THAN
              double_value: 10.0
            }
          }
        }
      }
    }
    start_state: "first_state"
  )pb");

  icon::ReactionHandle final_state_done;

  ASSERT_OK_AND_ASSIGN(
      StateMachineBuilderResult result,
      BuildStateMachine(
          state_machine,
          {.position_part_name = kPositionPartName,
           .force_torque_sensor_part_name = kForceTorqueSensorPartName,
           .task_params = DefaultTaskParams(),
           .force_control_settings = DefaultForceControlSettings()},
          final_state_done));

  ASSERT_OK_AND_ASSIGN(ActionDescriptor * tare_descriptor,
                       result.GetActionDescriptor(kTareActionName));
  EXPECT_EQ(tare_descriptor->ActionTypeName(),
            TareForceTorqueSensorInfo::kActionTypeName);

  ASSERT_OK_AND_ASSIGN(ActionDescriptor * first_state_descriptor,
                       result.GetActionDescriptor("first_state"));
  EXPECT_EQ(first_state_descriptor->ActionTypeName(),
            ForcePrimitiveInfo::kActionTypeName);

  EXPECT_THAT(result.GetActionDescriptor("non_existent_state"),
              StatusIs(absl::StatusCode::kNotFound,
                       HasSubstr("Action 'non_existent_state' not found")));
}

}  // namespace
}  // namespace intrinsic::icon::force_primitive
