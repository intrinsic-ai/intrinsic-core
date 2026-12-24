#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace abb_hardware_module {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;

auto Event(const char* name, bool value) {
  return ::testing::AllOf(Field(&RwsSignalEvent::name, name),
                          Field(&RwsSignalEvent::value, value));
}

TEST(ParseSignalStateEventsTest, ParsesControllerMessage) {
  // As received from a RobotWare 7.21 virtual controller.
  constexpr char kMessage[] =
      R"(<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"> <head><base href="https://host.docker.internal:5466/"/> </head> <body>  <div class="state"><a href="subscription/3" rel="group"></a> <ul> <li class="ios-signalstate-ev" title="EGM_DI1"><a href="/rw/iosystem/signals/EGM_DI1;state" rel="self"/><span class="lvalue">1</span><span class="lstate">not simulated</span><span class="quality">good</span><span class="time">577002</span> </li>  </ul> </div> </body></html>)";

  EXPECT_THAT(ParseSignalStateEvents(kMessage),
              ElementsAre(Event("EGM_DI1", true)));
}

TEST(ParseSignalStateEventsTest, ParsesSeveralEvents) {
  constexpr char kMessage[] =
      R"(<ul> <li class="ios-signalstate-ev" title="DI1"><a href="/rw/iosystem/signals/DI1;state" rel="self"/><span class="lvalue">0</span></li>
<li class="ios-signalstate-ev" title="DO1"><a href="/rw/iosystem/signals/DO1;state" rel="self"/>
<span class="lvalue">1</span></li></ul>)";

  EXPECT_THAT(ParseSignalStateEvents(kMessage),
              ElementsAre(Event("DI1", false), Event("DO1", true)));
}

TEST(ParseSignalStateEventsTest, IgnoresOtherContent) {
  EXPECT_THAT(ParseSignalStateEvents(""), IsEmpty());
  EXPECT_THAT(
      ParseSignalStateEvents(
          R"(<li class="other-ev" title="X"><span class="lvalue">1</span></li>)"),
      IsEmpty());
}

}  // namespace
}  // namespace abb_hardware_module
