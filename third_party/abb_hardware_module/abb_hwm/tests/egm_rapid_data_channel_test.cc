#include "third_party/abb_hardware_module/abb_hwm/digital_io/egm_rapid_data_channel.h"

#include <gtest/gtest.h>

#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"

namespace abb_hardware_module {
namespace {

TEST(EgmRapidDataChannelTest, ReplyHasNoRapidDataIfNotWritten) {
  EgmRapidDataChannel channel;
  egm_data::EgmSensor egm_sensor;
  egm_sensor.RAPIDtoRobot = egm_data::EgmRAPIDdata{.digVal = true};

  channel.FillReply(egm_sensor);

  EXPECT_FALSE(egm_sensor.RAPIDtoRobot.has_value());
}

TEST(EgmRapidDataChannelTest, ReplyCarriesWrittenDataForOneCycle) {
  EgmRapidDataChannel channel;
  egm_data::EgmRAPIDdata& to_robot = channel.to_robot();
  to_robot.digVal = true;
  to_robot.dnum.resize(2);
  to_robot.dnum << 1.0, 2.0;

  egm_data::EgmSensor egm_sensor;
  channel.FillReply(egm_sensor);
  ASSERT_TRUE(egm_sensor.RAPIDtoRobot.has_value());
  EXPECT_EQ(egm_sensor.RAPIDtoRobot->digVal, true);
  ASSERT_EQ(egm_sensor.RAPIDtoRobot->dnum.size(), 2);
  EXPECT_EQ(egm_sensor.RAPIDtoRobot->dnum(0), 1.0);
  EXPECT_EQ(egm_sensor.RAPIDtoRobot->dnum(1), 2.0);

  // Not written in the next cycle, so nothing is sent.
  channel.FillReply(egm_sensor);
  EXPECT_FALSE(egm_sensor.RAPIDtoRobot.has_value());
}

TEST(EgmRapidDataChannelTest, WrittenDataPersistsAcrossCycles) {
  EgmRapidDataChannel channel;
  channel.to_robot().dnum.resize(1);
  channel.to_robot().dnum(0) = 3.0;
  egm_data::EgmSensor egm_sensor;
  channel.FillReply(egm_sensor);
  channel.FillReply(egm_sensor);

  // Writing again re-sends the previous data.
  channel.to_robot();
  channel.FillReply(egm_sensor);
  ASSERT_TRUE(egm_sensor.RAPIDtoRobot.has_value());
  ASSERT_EQ(egm_sensor.RAPIDtoRobot->dnum.size(), 1);
  EXPECT_EQ(egm_sensor.RAPIDtoRobot->dnum(0), 3.0);
}

TEST(EgmRapidDataChannelTest, NoDataFromRobotInitially) {
  EgmRapidDataChannel channel;
  EXPECT_EQ(channel.from_robot(), nullptr);
}

TEST(EgmRapidDataChannelTest, OnReceivedStoresRapidData) {
  EgmRapidDataChannel channel;
  egm_data::EgmRobot egm_robot;
  egm_robot.RAPIDfromRobot = egm_data::EgmRAPIDdata{.digVal = false};
  egm_robot.RAPIDfromRobot->dnum.resize(1);
  egm_robot.RAPIDfromRobot->dnum(0) = 4.0;

  channel.OnReceived(egm_robot);

  ASSERT_NE(channel.from_robot(), nullptr);
  EXPECT_EQ(channel.from_robot()->digVal, false);
  ASSERT_EQ(channel.from_robot()->dnum.size(), 1);
  EXPECT_EQ(channel.from_robot()->dnum(0), 4.0);
}

TEST(EgmRapidDataChannelTest, OnReceivedWithoutRapidDataClearsIt) {
  EgmRapidDataChannel channel;
  egm_data::EgmRobot egm_robot;
  egm_robot.RAPIDfromRobot = egm_data::EgmRAPIDdata{};
  channel.OnReceived(egm_robot);
  ASSERT_NE(channel.from_robot(), nullptr);

  channel.OnReceived(egm_data::EgmRobot{});

  EXPECT_EQ(channel.from_robot(), nullptr);
}

}  // namespace
}  // namespace abb_hardware_module
