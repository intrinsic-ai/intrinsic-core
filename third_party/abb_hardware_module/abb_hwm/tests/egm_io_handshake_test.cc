#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_io_handshake.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>
#include <vector>

#include "third_party/abb_hardware_module/abb_hwm/digital_io/digital_io_types.h"
#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"
#include "third_party/abb_hardware_module/abb_hwm/tests/egm_cycle_test_helper.h"

namespace abb_hardware_module {
namespace {

using ::testing::ElementsAre;

constexpr EgmIoHandshake::Options kOptions = {.ack_timeout_cycles = 10,
                                              .input_refresh_cycles = 5};

// One input and two outputs.
class EgmIoHandshakeTest : public ::testing::Test {
 protected:
  EgmIoHandshakeTest() : handshake_(channel_, kOptions) {
    handshake_.Reset(/*num_inputs=*/1, /*num_outputs=*/2);
  }

  std::optional<Frame> Cycle(
      const std::optional<std::vector<double>>& report = std::nullopt) {
    return RunCycle(
        channel_, report, [this] { handshake_.ReadInputs(state_); },
        [this] { handshake_.WriteOutputs(command_); });
  }

  void SetOutput(int index, bool value) {
    command_.value[index] = value;
    ++command_.generation;
  }

  EgmRapidDataChannel channel_;
  EgmIoHandshake handshake_;
  DigitalOutputCommand command_;
  DigitalIoState state_;
};

TEST_F(EgmIoHandshakeTest, FirstFrameIsSentRightAway) {
  SetOutput(1, true);
  std::optional<Frame> frame = Cycle();
  ASSERT_TRUE(frame.has_value());
  // [seq, n_out, out_1, out_2, seq]
  EXPECT_THAT(frame->dnum, ElementsAre(1, 2, 0, 1, 1));
  EXPECT_TRUE(frame->dig_val);
}

TEST_F(EgmIoHandshakeTest, SendsCurrentFrameEveryCycleWithoutFlipping) {
  const std::optional<Frame> first = Cycle();
  ASSERT_TRUE(first.has_value());
  for (int i = 1; i < kOptions.ack_timeout_cycles; ++i) {
    std::optional<Frame> frame = Cycle();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->dnum, first->dnum);
    EXPECT_EQ(frame->dig_val, first->dig_val);
  }
}

TEST_F(EgmIoHandshakeTest, AtMostOneFrameInFlight) {
  Cycle();
  SetOutput(0, true);
  for (int i = 1; i < kOptions.ack_timeout_cycles; ++i) {
    std::optional<Frame> frame = Cycle();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->dnum[0], 1);
    EXPECT_EQ(frame->dnum[2], 0);
  }
}

TEST_F(EgmIoHandshakeTest, AckUpdatesStateAndAppliedGeneration) {
  SetOutput(0, true);
  Cycle();
  EXPECT_FALSE(state_.inputs_valid);

  Cycle(Report(/*ack=*/1, /*input=*/1, /*out_1=*/1, /*out_2=*/0));
  EXPECT_TRUE(state_.inputs_valid);
  EXPECT_TRUE(state_.outputs_valid);
  EXPECT_TRUE(state_.inputs[0]);
  EXPECT_TRUE(state_.output_actual[0]);
  EXPECT_FALSE(state_.output_actual[1]);
  EXPECT_EQ(state_.applied_generation, command_.generation);
}

TEST_F(EgmIoHandshakeTest, StaleAckIsIgnored) {
  SetOutput(0, true);
  Cycle();
  // Acknowledges a frame of an earlier run.
  std::optional<Frame> frame = Cycle(Report(/*ack=*/7, 0, 0, 0));
  EXPECT_EQ(state_.applied_generation, 0);
  // Still in flight: no new frame.
  ASSERT_TRUE(frame.has_value());
  EXPECT_EQ(frame->dnum[0], 1);
  // The values are reported nevertheless.
  EXPECT_TRUE(state_.inputs_valid);
}

TEST_F(EgmIoHandshakeTest, ReportWithDifferentLayoutIsIgnored) {
  Cycle();
  Cycle(std::vector<double>{1, 0, 0});
  EXPECT_FALSE(state_.inputs_valid);
  EXPECT_FALSE(state_.outputs_valid);
}

TEST_F(EgmIoHandshakeTest, ResendsWithNewSeqAfterAckTimeout) {
  const std::optional<Frame> first = Cycle();
  std::optional<Frame> frame;
  for (int i = 1; i < kOptions.ack_timeout_cycles; ++i) {
    frame = Cycle();
    EXPECT_EQ(frame->dnum[0], 1);
  }
  frame = Cycle();
  ASSERT_TRUE(frame.has_value());
  EXPECT_THAT(frame->dnum, ElementsAre(2, 2, 0, 0, 2));
  EXPECT_NE(frame->dig_val, first->dig_val);
}

TEST_F(EgmIoHandshakeTest, ChangesWhileInFlightCoalesce) {
  Cycle();
  SetOutput(0, true);
  Cycle();
  SetOutput(1, true);
  Cycle();
  // The ack of frame 1 lets the latest command go out as frame 2.
  std::optional<Frame> frame = Cycle(Report(/*ack=*/1, 0, 0, 0));
  ASSERT_TRUE(frame.has_value());
  EXPECT_THAT(frame->dnum, ElementsAre(2, 2, 1, 1, 2));
  EXPECT_EQ(state_.applied_generation, 0);

  frame = Cycle(Report(/*ack=*/2, 0, 1, 1));
  EXPECT_EQ(state_.applied_generation, command_.generation);
  // Nothing changed since, so no new frame until the refresh.
  EXPECT_EQ(frame->dnum[0], 2);
}

TEST_F(EgmIoHandshakeTest, RefreshesInputsPeriodically) {
  std::optional<Frame> frame = Cycle();
  const bool first_level = frame->dig_val;
  frame = Cycle(Report(/*ack=*/1, 0, 0, 0));
  for (int i = 2; i < kOptions.input_refresh_cycles; ++i) {
    frame = Cycle(Report(/*ack=*/1, 0, 0, 0));
    EXPECT_EQ(frame->dnum[0], 1);
  }
  frame = Cycle(Report(/*ack=*/1, 0, 0, 0));
  EXPECT_EQ(frame->dnum[0], 2);
  EXPECT_NE(frame->dig_val, first_level);
}

TEST_F(EgmIoHandshakeTest, ResetContinuesSeqAndInvalidatesState) {
  Cycle();
  Cycle(Report(/*ack=*/1, 1, 0, 0));
  ASSERT_TRUE(state_.inputs_valid);

  handshake_.Reset(1, 2);
  // An ack of the frame before the reset does not count.
  std::optional<Frame> frame = Cycle(std::vector<double>{1, 1});
  EXPECT_FALSE(state_.inputs_valid);
  EXPECT_EQ(frame->dnum[0], 2);
}

}  // namespace
}  // namespace abb_hardware_module
