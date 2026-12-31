#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_digital_io_backend.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"

namespace abb_hardware_module {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;
using ::testing::UnorderedElementsAre;

// Signal values and RWS sessions of a simulated controller.
struct FakeController {
  // Sets a signal as if changed on the controller, which notifies subscribers.
  void Change(const std::string& name, bool value) {
    values[name] = value;
    events.push_back({.name = name, .value = value});
  }

  absl::flat_hash_map<std::string, bool> values;
  std::vector<RwsSignalEvent> events;
  // Values written through RWS, in order.
  std::vector<std::pair<std::string, bool>> writes;
  std::vector<std::string> subscribed;
  int sessions_opened = 0;
  int sessions_closed = 0;
  bool fail_connect = false;
  bool fail_writes = false;
  bool fail_get_signal = false;
  bool fail_subscribe = false;
  bool fail_wait_for_events = false;
};

class FakeSignalApi : public RwsSignalApi {
 public:
  explicit FakeSignalApi(FakeController& controller) : controller_(controller) {
    ++controller_.sessions_opened;
  }
  ~FakeSignalApi() override { ++controller_.sessions_closed; }

  absl::StatusOr<bool> GetSignal(absl::string_view name) override {
    if (controller_.fail_get_signal) {
      return absl::UnavailableError("get signal failed");
    }
    auto it = controller_.values.find(name);
    if (it == controller_.values.end()) {
      return absl::NotFoundError("unknown signal");
    }
    return it->second;
  }

  absl::Status SetSignal(absl::string_view name, bool value) override {
    if (controller_.fail_writes) {
      return absl::UnavailableError("write failed");
    }
    controller_.writes.emplace_back(name, value);
    controller_.Change(std::string(name), value);
    return absl::OkStatus();
  }

  absl::Status Subscribe(const std::vector<std::string>& names) override {
    if (controller_.fail_subscribe) {
      return absl::UnavailableError("subscribe failed");
    }
    controller_.subscribed = names;
    return absl::OkStatus();
  }

  absl::StatusOr<std::vector<RwsSignalEvent>> WaitForEvents(
      absl::Duration timeout) override {
    if (controller_.fail_wait_for_events) {
      return absl::UnavailableError("wait for events failed");
    }
    return std::exchange(controller_.events, {});
  }

 private:
  FakeController& controller_;
};

class RwsDigitalIoBackendTest : public ::testing::Test {
 protected:
  RwsDigitalIoBackendTest()
      : backend_(
            [this]() -> absl::StatusOr<std::unique_ptr<RwsSignalApi>> {
              if (controller_.fail_connect) {
                return absl::UnavailableError("connect failed");
              }
              return std::make_unique<FakeSignalApi>(controller_);
            },
            {.command_poll_interval = absl::ZeroDuration(),
             .retry_delay = absl::ZeroDuration()}) {
    controller_.values = {{"DI1", true}, {"DO1", false}, {"DO2", true}};
    EXPECT_TRUE(
        backend_
            .PrepareController({.inputs = {"DI1"}, .outputs = {"DO1", "DO2"}})
            .ok());
  }

  DigitalIoState ReadState() {
    DigitalIoState state;
    EXPECT_TRUE(backend_.ReadInputs(state).ok());
    return state;
  }

  void Command(bool do1, bool do2, uint32_t generation) {
    DigitalOutputCommand command{.generation = generation};
    command.value[0] = do1;
    command.value[1] = do2;
    EXPECT_TRUE(backend_.WriteOutputs(command).ok());
  }

  FakeController controller_;
  RwsDigitalIoBackend backend_;
};

TEST_F(RwsDigitalIoBackendTest, LostEventIsNotSeenBeforeFullRead) {
  backend_.RunOnce();
  // Changed on the controller without an event reaching the backend.
  controller_.values["DI1"] = false;
  backend_.RunOnce();

  EXPECT_TRUE(ReadState().inputs[0]);
}

TEST(RwsDigitalIoBackendFullReadTest, FullReadCatchesLostEvent) {
  FakeController controller;
  controller.values = {{"DI1", true}, {"DO1", false}};
  RwsDigitalIoBackend backend(
      [&controller]() -> absl::StatusOr<std::unique_ptr<RwsSignalApi>> {
        return std::make_unique<FakeSignalApi>(controller);
      },
      {.command_poll_interval = absl::ZeroDuration(),
       .retry_delay = absl::ZeroDuration(),
       .full_read_interval = absl::ZeroDuration()});
  ASSERT_TRUE(
      backend.PrepareController({.inputs = {"DI1"}, .outputs = {"DO1"}}).ok());
  backend.RunOnce();
  // Changed on the controller without an event reaching the backend.
  controller.values["DI1"] = false;
  controller.values["DO1"] = true;
  backend.RunOnce();

  DigitalIoState state;
  ASSERT_TRUE(backend.ReadInputs(state).ok());
  EXPECT_FALSE(state.inputs[0]);
  EXPECT_TRUE(state.output_actual[0]);
}

TEST_F(RwsDigitalIoBackendTest, StateIsInvalidBeforeConnecting) {
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);
}

TEST_F(RwsDigitalIoBackendTest, ConnectReadsAllSignalsAndSubscribes) {
  backend_.RunOnce();

  EXPECT_THAT(controller_.subscribed, ElementsAre("DI1", "DO1", "DO2"));
  DigitalIoState state = ReadState();
  EXPECT_TRUE(state.inputs_valid);
  EXPECT_TRUE(state.outputs_valid);
  EXPECT_TRUE(state.inputs[0]);
  EXPECT_FALSE(state.output_actual[0]);
  EXPECT_TRUE(state.output_actual[1]);
}

TEST_F(RwsDigitalIoBackendTest, SubscribeFailureInvalidatesStateAndRetries) {
  controller_.fail_subscribe = true;
  backend_.RunOnce();
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);

  controller_.fail_subscribe = false;
  backend_.RunOnce();
  state = ReadState();
  EXPECT_TRUE(state.inputs_valid);
  EXPECT_TRUE(state.outputs_valid);
}

TEST_F(RwsDigitalIoBackendTest, GetSignalFailureInvalidatesStateAndRetries) {
  controller_.fail_get_signal = true;
  backend_.RunOnce();
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);

  controller_.fail_get_signal = false;
  backend_.RunOnce();
  state = ReadState();
  EXPECT_TRUE(state.inputs_valid);
  EXPECT_TRUE(state.outputs_valid);
}

TEST_F(RwsDigitalIoBackendTest, WaitForEventsFailureInvalidatesStateAndRetries) {
  backend_.RunOnce();
  EXPECT_TRUE(ReadState().inputs_valid);

  controller_.fail_wait_for_events = true;
  backend_.RunOnce();
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);

  controller_.fail_wait_for_events = false;
  backend_.RunOnce();
  state = ReadState();
  EXPECT_TRUE(state.inputs_valid);
  EXPECT_TRUE(state.outputs_valid);
}

TEST_F(RwsDigitalIoBackendTest, BaselineCommandWritesNothing) {
  backend_.RunOnce();
  // Differs from the actual values, but is the first command.
  Command(/*do1=*/true, /*do2=*/false, /*generation=*/5);
  backend_.RunOnce();
  backend_.RunOnce();

  EXPECT_THAT(controller_.writes, IsEmpty());
  EXPECT_EQ(ReadState().applied_generation, 5);
}

TEST_F(RwsDigitalIoBackendTest, WritesOnlyChangedOutputsOnce) {
  backend_.RunOnce();
  Command(/*do1=*/false, /*do2=*/true, /*generation=*/1);
  backend_.RunOnce();

  Command(/*do1=*/true, /*do2=*/true, /*generation=*/2);
  backend_.RunOnce();
  backend_.RunOnce();

  EXPECT_THAT(controller_.writes, ElementsAre(Pair("DO1", true)));
  DigitalIoState state = ReadState();
  EXPECT_EQ(state.applied_generation, 2);
  EXPECT_TRUE(state.output_actual[0]);
}

TEST_F(RwsDigitalIoBackendTest, ReportsButDoesNotOverwriteExternalChanges) {
  backend_.RunOnce();
  Command(/*do1=*/false, /*do2=*/true, /*generation=*/1);
  backend_.RunOnce();

  controller_.Change("DO1", true);
  controller_.Change("DI1", false);
  backend_.RunOnce();
  DigitalIoState state = ReadState();
  EXPECT_TRUE(state.output_actual[0]);
  EXPECT_FALSE(state.inputs[0]);

  // Only DO2 changed in the command, DO1 keeps its external value.
  Command(/*do1=*/false, /*do2=*/false, /*generation=*/2);
  backend_.RunOnce();
  EXPECT_THAT(controller_.writes, ElementsAre(Pair("DO2", false)));
  EXPECT_TRUE(controller_.values["DO1"]);
}

TEST_F(RwsDigitalIoBackendTest, LastCommandWins) {
  backend_.RunOnce();
  Command(/*do1=*/false, /*do2=*/true, /*generation=*/1);
  backend_.RunOnce();

  // Changed and changed back before the worker saw it: nothing to write.
  Command(/*do1=*/true, /*do2=*/true, /*generation=*/2);
  Command(/*do1=*/false, /*do2=*/true, /*generation=*/3);
  backend_.RunOnce();

  EXPECT_THAT(controller_.writes, IsEmpty());
  EXPECT_EQ(ReadState().applied_generation, 3);
}

TEST_F(RwsDigitalIoBackendTest, WriteErrorInvalidatesStateAndRetries) {
  backend_.RunOnce();
  Command(/*do1=*/false, /*do2=*/true, /*generation=*/1);
  backend_.RunOnce();

  controller_.fail_writes = true;
  Command(/*do1=*/true, /*do2=*/false, /*generation=*/2);
  backend_.RunOnce();
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);
  EXPECT_EQ(state.applied_generation, 1);
  EXPECT_EQ(controller_.sessions_closed, 1);

  controller_.fail_writes = false;
  backend_.RunOnce();  // Reconnects.
  backend_.RunOnce();  // Writes.
  EXPECT_EQ(controller_.sessions_opened, 2);
  EXPECT_THAT(controller_.writes,
              UnorderedElementsAre(Pair("DO1", true), Pair("DO2", false)));
  state = ReadState();
  EXPECT_TRUE(state.inputs_valid);
  EXPECT_TRUE(state.outputs_valid);
  EXPECT_EQ(state.applied_generation, 2);
}

TEST_F(RwsDigitalIoBackendTest, ConnectErrorKeepsStateInvalid) {
  controller_.fail_connect = true;
  backend_.RunOnce();

  EXPECT_FALSE(ReadState().inputs_valid);
  EXPECT_EQ(controller_.sessions_opened, 0);

  controller_.fail_connect = false;
  backend_.RunOnce();
  EXPECT_TRUE(ReadState().inputs_valid);
}

TEST_F(RwsDigitalIoBackendTest, StopEndsSessionAndInvalidatesState) {
  backend_.RunOnce();
  ASSERT_TRUE(ReadState().inputs_valid);

  EXPECT_TRUE(backend_.Stop().ok());
  EXPECT_EQ(controller_.sessions_opened, 1);
  EXPECT_EQ(controller_.sessions_closed, 1);
  DigitalIoState state = ReadState();
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);

  // Idempotent.
  EXPECT_TRUE(backend_.Stop().ok());
  EXPECT_EQ(controller_.sessions_closed, 1);
}

}  // namespace
}  // namespace abb_hardware_module
