#include "src/usb_dmx/usb_dmx_service.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "testing/fake_device_scanner.h"
#include "testing/fake_serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::IsEmpty;
using ::testing::SizeIs;

constexpr std::array<uint8_t, 2> kSlots = {10, 20};

UsbDeviceInfo Usb(UsbId id, std::string product, std::string serial,
                  std::string port_path) {
  UsbDeviceInfo info;
  info.id = id;
  info.product = std::move(product);
  info.serial = std::move(serial);
  info.location = "1-1";
  info.port_path = std::move(port_path);
  return info;
}

const UsbDeviceInfo kOpen = Usb({.vendor = 0x0403, .product = 0x6001},
                                "FT232R USB UART", "A600", "/dev/ttyUSB0");

std::vector<uint8_t> Request(uint8_t label) {
  return {0x7E, label, 0x00, 0x00, 0xE7};
}

std::vector<uint8_t> Reply(uint8_t label, std::vector<uint8_t> data) {
  std::vector<uint8_t> message = {0x7E, label,
                                  static_cast<uint8_t>(data.size()), 0x00};
  message.insert(message.end(), data.begin(), data.end());
  message.push_back(0xE7);
  return message;
}

class UsbDmxServiceTest : public testing::Test {
 protected:
  void Run(const std::vector<std::string>& assignments) {
    UsbDmxConfig config;
    for (const std::string& text : assignments) {
      config.devices.push_back(ParseDeviceAssignment(text).value());
    }
    service_ = std::make_unique<UsbDmxService>(io_.get_executor(), scanner_,
                                               opener_, std::move(config),
                                               absl::Milliseconds(5));
    service_->Start();
    runner_ = std::jthread([this] { io_.run(); });
  }
  void TearDown() override {
    work_.reset();
    io_.stop();
    runner_ = {};
    service_.reset();
  }
  // Waits up to 5 s for the table to satisfy `ok`.
  bool AwaitTable(const std::function<bool(const DeviceTable&)>& ok) {
    const absl::Time deadline = absl::Now() + absl::Seconds(5);
    while (absl::Now() < deadline) {
      if (ok(service_->Table())) return true;
      absl::SleepFor(absl::Milliseconds(1));
    }
    return false;
  }
  static bool PortReady(const DeviceTable& table) {
    return table.devices.size() == 1 && !table.devices[0].ports.empty() &&
           table.devices[0].ports[0].state == PortState::kReady;
  }

  asio::io_context io_;
  asio::executor_work_guard<asio::io_context::executor_type> work_ =
      asio::make_work_guard(io_);
  FakeDeviceScanner scanner_;
  FakeSerialPortOpener opener_;
  std::unique_ptr<UsbDmxService> service_;
  std::jthread runner_;
};

TEST_F(UsbDmxServiceTest, AConfiguredDeviceIsOpenedAndPlaysItsUniverse) {
  auto line = opener_.Line("/dev/ttyUSB0");
  scanner_.Set({kOpen});
  Run({"A600=open-dmx:7"});
  ASSERT_TRUE(AwaitTable(PortReady));

  EXPECT_THAT(service_->Find(
                  {.usb = std::nullopt, .serial = std::nullopt, .universe = 8}),
              IsEmpty());
  EXPECT_THAT(service_->Find({.usb = UsbId{0x0403, 0x6002},
                              .serial = std::nullopt,
                              .universe = 7}),
              IsEmpty());
  const auto ports =
      service_->Find({.usb = UsbId{.vendor = 0x0403, .product = 0x6001},
                      .serial = 0,
                      .universe = 7});
  ASSERT_THAT(ports, SizeIs(1));
  ASSERT_TRUE(ports[0]->Send(kSlots).ok());
  ASSERT_TRUE(line->AwaitEvents(5));  // configure, purge, break, MAB, frame
  EXPECT_EQ(line->events()[4],
            (SerialEvent{SerialEvent::Kind::kWrite, {0x00, 10, 20}}));
}

TEST_F(UsbDmxServiceTest, UnplugTakesThePortOfflineAndReplugResendsTheFrame) {
  opener_.Line("/dev/ttyUSB0");
  scanner_.Set({kOpen});
  Run({"A600=open-dmx:7"});
  ASSERT_TRUE(AwaitTable(PortReady));
  const auto ports = service_->Find(
      {.usb = std::nullopt, .serial = std::nullopt, .universe = 7});
  ASSERT_THAT(ports, SizeIs(1));
  ASSERT_TRUE(ports[0]->Send(kSlots).ok());

  scanner_.Set({});
  opener_.Unplug("/dev/ttyUSB0");
  ASSERT_TRUE(AwaitTable([](const DeviceTable& table) {
    return table.devices.size() == 1 &&
           table.devices[0].ports[0].state == PortState::kOffline;
  }));
  EXPECT_FALSE(ports[0]->Send(kSlots).ok());

  // Back on another path: the same port object, and the last frame goes out
  // without a new Send().
  UsbDeviceInfo replugged = kOpen;
  replugged.port_path = "/dev/ttyUSB3";
  auto line = opener_.Line("/dev/ttyUSB3");
  scanner_.Set({replugged});
  ASSERT_TRUE(AwaitTable(PortReady));
  ASSERT_TRUE(line->AwaitEvents(5));
  EXPECT_EQ(line->events()[4],
            (SerialEvent{SerialEvent::Kind::kWrite, {0x00, 10, 20}}));
}

TEST_F(UsbDmxServiceTest, AProIsProbedBeforeItIsOpened) {
  auto line = opener_.Line("/dev/ttyUSB0");
  scanner_.Set({Usb({.vendor = 0x0403, .product = 0x6001}, "DMX USB PRO", "EN1",
                    "/dev/ttyUSB0")});
  Run({"EN1=auto:1"});
  ASSERT_TRUE(AwaitTable(PortReady));
  const DeviceEntry device = service_->Table().devices[0];
  EXPECT_EQ(device.kind, "enttec-pro");
  EXPECT_EQ(device.confidence, "probed");
  EXPECT_EQ(opener_.opens(), 2);  // the probe, then the driver
}

TEST_F(UsbDmxServiceTest, AWriteErrorShowsOnThePort) {
  auto line = opener_.Line("/dev/ttyUSB0");
  line->FailWrites(true);
  scanner_.Set({kOpen});
  Run({"A600=open-dmx:7"});
  ASSERT_TRUE(AwaitTable(PortReady));
  const auto ports = service_->Find(
      {.usb = std::nullopt, .serial = std::nullopt, .universe = 7});
  ASSERT_THAT(ports, SizeIs(1));
  ASSERT_TRUE(ports[0]->Send(kSlots).ok());
  ASSERT_TRUE(AwaitTable([](const DeviceTable& table) {
    return table.devices[0].ports[0].state == PortState::kError;
  }));
  EXPECT_EQ(service_->Table().devices[0].ports[0].error, "fake write failure");
}

TEST_F(UsbDmxServiceTest, AReplacedProbesAnswerIsIgnored) {
  // The first plug-in never answers; the replug, on a new path, does.
  const UsbDeviceInfo first = Usb({.vendor = 0x1FC9, .product = 0x0094},
                                  "ultraDMX MAX", "MAX1", "/dev/ttyACM0");
  UsbDeviceInfo replugged = first;
  replugged.port_path = "/dev/ttyACM1";
  opener_.Line(first.port_path);
  auto line = opener_.Line(replugged.port_path);
  line->ReplyTo(Request(0x4D), Reply(0x4D, {0x6B, 0x6A, 'D', 'M', 'X'}));
  line->ReplyTo(Request(0x4E), Reply(0x4E, {0x09, 0x00, 'u'}));
  line->ReplyTo(Request(0x63), Reply(0x63, {1}));
  line->ReplyTo(Request(0x71), Reply(0x71, {0, 0, 0, 0}));
  opener_.HoldOpens(true);
  scanner_.Set({first});
  Run({"MAX1=auto:1"});
  ASSERT_TRUE(opener_.AwaitHeldOpen());

  // The replug's scan replaces the first probe, which answers meanwhile.
  scanner_.Set({replugged});
  ASSERT_TRUE(scanner_.AwaitServed());
  opener_.HoldOpens(false);
  EXPECT_TRUE(AwaitTable(PortReady));
}

TEST_F(UsbDmxServiceTest, AReplacedProbeThatHangsDoesNotStopTheScans) {
  const UsbDeviceInfo first = Usb({.vendor = 0x1FC9, .product = 0x0094},
                                  "ultraDMX MAX", "MAX1", "/dev/ttyACM0");
  UsbDeviceInfo replugged = first;
  replugged.port_path = "/dev/ttyACM1";
  opener_.Line(first.port_path);
  opener_.Line(replugged.port_path);
  opener_.HoldOpens(true);
  scanner_.Set({first});
  Run({"MAX1=auto:1"});
  ASSERT_TRUE(opener_.AwaitHeldOpen());

  // The replug replaces the probe that hangs in its open; the scans go on.
  scanner_.Set({replugged});
  ASSERT_TRUE(scanner_.AwaitServed());
  scanner_.Set({replugged});
  const bool scanned = scanner_.AwaitServed();
  opener_.HoldOpens(false);
  EXPECT_TRUE(scanned);
}

TEST_F(UsbDmxServiceTest, AReplacedDriversErrorLeavesItsSuccessorAlone) {
  auto first = opener_.Line("/dev/ttyUSB0");
  scanner_.Set({kOpen});
  Run({"A600=open-dmx:7"});
  ASSERT_TRUE(AwaitTable(PortReady));
  const auto ports = service_->Find(
      {.usb = std::nullopt, .serial = std::nullopt, .universe = 7});
  ASSERT_THAT(ports, SizeIs(1));
  first->HoldWrites(true);
  ASSERT_TRUE(ports[0]->Send(kSlots).ok());
  ASSERT_TRUE(first->AwaitEvents(4));  // configure, purge, break, MAB

  // The replug's scan closes the first driver, whose write then fails.
  UsbDeviceInfo replugged = kOpen;
  replugged.port_path = "/dev/ttyUSB3";
  auto line = opener_.Line(replugged.port_path);
  scanner_.Set({replugged});
  ASSERT_TRUE(scanner_.AwaitServed());
  first->FailWrites(true);
  first->HoldWrites(false);
  ASSERT_TRUE(line->AwaitEvents(5));
  absl::SleepFor(absl::Milliseconds(50));  // time for a stale error to land
  EXPECT_TRUE(PortReady(service_->Table()));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
