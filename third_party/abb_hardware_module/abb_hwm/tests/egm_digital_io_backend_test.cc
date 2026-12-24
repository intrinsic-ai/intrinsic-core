#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_digital_io_backend.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <vector>

#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_io_handshake.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"
#include "third_party/abb_hardware_module/abb_hwm/tests/egm_cycle_test_helper.h"

namespace abb_hardware_module {
namespace {

using ::testing::ElementsAre;

constexpr EgmIoHandshake::Options kOptions = {.ack_timeout_cycles = 10,
                                              .input_refresh_cycles = 5};

TEST(EgmDigitalIoBackendTest, ExchangesFramesOnlyWhileStarted) {
  EgmRapidDataChannel channel;
  const std::unique_ptr<RwsClient> no_rws_client;
  EgmDigitalIoBackend backend(channel, no_rws_client, kOptions);
  DigitalIoState state;
  const DigitalOutputCommand command;
  auto cycle = [&](const std::optional<std::vector<double>>& report) {
    return RunCycle(
        channel, report, [&] { ASSERT_TRUE(backend.ReadInputs(state).ok()); },
        [&] { ASSERT_TRUE(backend.WriteOutputs(command).ok()); });
  };

  EXPECT_FALSE(cycle(std::nullopt).has_value());

  ASSERT_TRUE(backend.Start().ok());
  // Without PrepareController, there are no signals.
  std::optional<Frame> frame = cycle(std::nullopt);
  ASSERT_TRUE(frame.has_value());
  EXPECT_THAT(frame->dnum, ElementsAre(1, 0, 1));
  cycle(std::vector<double>{1, 0, 0});
  EXPECT_TRUE(state.inputs_valid);

  ASSERT_TRUE(backend.Stop().ok());
  EXPECT_FALSE(cycle(std::vector<double>{1, 0, 0}).has_value());
  EXPECT_FALSE(state.inputs_valid);
  EXPECT_FALSE(state.outputs_valid);

  // Restarting continues the sequence numbers.
  ASSERT_TRUE(backend.Start().ok());
  frame = cycle(std::nullopt);
  ASSERT_TRUE(frame.has_value());
  EXPECT_EQ(frame->dnum[0], 2);
}

TEST(EgmDigitalIoBackendTest, PrepareControllerNeedsRws) {
  EgmRapidDataChannel channel;
  const std::unique_ptr<RwsClient> no_rws_client;
  EgmDigitalIoBackend backend(channel, no_rws_client, kOptions);
  EXPECT_FALSE(backend.PrepareController({.inputs = {"DI1"}}).ok());
}

}  // namespace
}  // namespace abb_hardware_module
