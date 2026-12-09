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
#include "src/platform/asio.h"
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

}  // namespace
}  // namespace wsc_server::usb_dmx
