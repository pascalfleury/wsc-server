#include "src/usb_dmx/port_driver.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "absl/status/status.h"
#include "absl/synchronization/notification.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/widget.h"
#include "testing/fake_serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;
using Kind = SerialEvent::Kind;

constexpr std::array<uint8_t, 2> kSlots = {10, 20};

class PortDriverTest : public testing::Test {
 protected:
  std::unique_ptr<PortDriver> Start(DeviceShape shape) {
    return std::make_unique<PortDriver>(std::move(shape),
                                        std::make_unique<FakeSerialPort>(line_),
                                        [this](absl::Status status) {
                                          error_ = std::move(status);
                                          failed_.Notify();
                                        });
  }
  std::vector<Kind> Kinds() const {
    std::vector<Kind> kinds;
    for (const SerialEvent& event : line_->events()) {
      kinds.push_back(event.kind);
    }
    return kinds;
  }

  std::shared_ptr<FakeSerialLine> line_ = std::make_shared<FakeSerialLine>();
  absl::Status error_;
  absl::Notification failed_;
};

TEST_F(PortDriverTest, AProWritesOneMessagePerNewFrame) {
  std::vector<uint8_t> message = {0x7E, 0x06, 25, 0x00, 0x00, 10, 20};
  message.resize(5 + 24);  // the fewest slots that a widget takes
  message.push_back(0xE7);
  auto driver = Start(DefaultShape(WidgetKind::kEnttecPro));
  driver->Send(0, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(3));
  driver.reset();
  EXPECT_THAT(line_->events(),
              ElementsAre(Field(&SerialEvent::kind, Kind::kConfigure),
                          Field(&SerialEvent::kind, Kind::kPurge),
                          SerialEvent{Kind::kWrite, message}));
  EXPECT_EQ(line_->settings().baud, 250'000u);
  EXPECT_FALSE(line_->settings().rts);
}

TEST_F(PortDriverTest, TheMk2EnablesItsSecondPortAndUsesLabelA9) {
  auto driver = Start(DefaultShape(WidgetKind::kEnttecProMk2));
  driver->Send(1, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(5));
  driver.reset();
  const std::vector<SerialEvent> events = line_->events();
  ASSERT_EQ(events.size(), 5u);
  EXPECT_THAT(events[2].bytes, ElementsAre(0x7E, 0x0D, 0x04, 0x00, 0xAD, 0x88,
                                           0xD0, 0xC8, 0xE7));
  EXPECT_THAT(events[3].bytes,
              ElementsAre(0x7E, 0xCB, 0x02, 0x00, 0x01, 0x01, 0xE7));
  EXPECT_EQ(events[4].bytes[1], 0xA9);
}

TEST_F(PortDriverTest, ADmxKingUsesThePhysicalPortInItsLabel) {
  auto driver = Start({.kind = WidgetKind::kDmxKingUltra, .outputs = {0, 3}});
  driver->Send(1, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(3));
  driver.reset();
  EXPECT_EQ(line_->events()[2].bytes[1], 0x67);  // 0x64 + port 3
}

TEST_F(PortDriverTest, OpenDmxRepeatsBreakAndFrameWithoutNewData) {
  auto driver = Start(DefaultShape(WidgetKind::kOpenDmx));
  absl::SleepFor(absl::Milliseconds(5));
  EXPECT_THAT(Kinds(), ElementsAre(Kind::kConfigure, Kind::kPurge));  // idle
  driver->Send(0, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(2 + 3 * 3));  // three frames at 30 Hz
  driver.reset();
  const std::vector<SerialEvent> events = line_->events();
  for (size_t frame = 0; frame < 3; ++frame) {
    const size_t at = 2 + frame * 3;
    EXPECT_EQ(events[at].kind, Kind::kBreakOn);
    EXPECT_EQ(events[at + 1].kind, Kind::kBreakOff);
    EXPECT_EQ(events[at + 2], (SerialEvent{Kind::kWrite, {0x00, 10, 20}}));
  }
}

TEST_F(PortDriverTest, AReleasedOpenDmxLineGoesQuietUntilTheNextFrame) {
  auto driver = Start(DefaultShape(WidgetKind::kOpenDmx));
  driver->Send(0, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(2 + 3));
  driver->Release(0);
  absl::SleepFor(absl::Milliseconds(100));  // three frame periods
  const size_t quiet = line_->events().size();
  absl::SleepFor(absl::Milliseconds(100));
  EXPECT_EQ(line_->events().size(), quiet);
  driver->Send(0, kSlots);
  EXPECT_TRUE(line_->AwaitEvents(quiet + 3));
}

TEST_F(PortDriverTest, AWriteErrorIsReportedOnceAndStopsTheDriver) {
  line_->FailWrites(true);
  auto driver = Start(DefaultShape(WidgetKind::kEnttecPro));
  driver->Send(0, kSlots);
  ASSERT_TRUE(failed_.WaitForNotificationWithTimeout(absl::Seconds(5)));
  EXPECT_EQ(error_.code(), absl::StatusCode::kUnavailable);
  driver->Send(0, kSlots);  // ignored: the driver has stopped
  driver.reset();
}

}  // namespace
}  // namespace wsc_server::usb_dmx
