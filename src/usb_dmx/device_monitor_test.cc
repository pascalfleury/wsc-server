#include "src/usb_dmx/device_monitor.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/api/device_list.h"
#include "src/usb_dmx/hal/usb_device_info.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;
using ::testing::Pair;
using ::testing::SizeIs;

UsbDeviceInfo Usb(UsbId id, std::string product, std::string serial,
                  std::string location, std::string port_path) {
  UsbDeviceInfo info;
  info.id = id;
  info.product = std::move(product);
  info.serial = std::move(serial);
  info.location = std::move(location);
  info.port_path = std::move(port_path);
  return info;
}

const UsbDeviceInfo kPro = Usb({.vendor = 0x0403, .product = 0x6001},
                               "DMX USB PRO", "EN1", "1-1", "/dev/ttyUSB0");
const UsbDeviceInfo kOpen =
    Usb({.vendor = 0x0403, .product = 0x6001}, "FT232R USB UART", "A600", "1-2",
        "/dev/ttyUSB1");
const UsbDeviceInfo kArduino =
    Usb({.vendor = 0x2341, .product = 0x0043}, "Arduino Uno", "7563", "1-3",
        "/dev/ttyACM0");

UsbDmxConfig Config(const std::vector<std::string>& assignments) {
  UsbDmxConfig config;
  for (const std::string& text : assignments) {
    config.devices.push_back(ParseDeviceAssignment(text).value());
  }
  return config;
}

const DeviceEntry& Device(const DeviceMonitor& monitor, size_t i) {
  return monitor.table().devices.at(i);
}

TEST(DeviceMonitorTest, AConfiguredProIsProbedOpenedAndGoesOffline) {
  DeviceMonitor monitor(Config({"EN1=auto:3"}));
  DeviceMonitor::Actions actions = monitor.OnScan({kPro});
  ASSERT_THAT(actions.probe,
              ElementsAre(Field(&KeyedDevice::key, "0403:6001:EN1:0")));
  EXPECT_THAT(actions.open, IsEmpty());
  EXPECT_EQ(Device(monitor, 0).state, DeviceState::kProbing);

  actions = monitor.OnProbed("0403:6001:EN1:0", std::nullopt);
  ASSERT_THAT(actions.open, SizeIs(1));
  EXPECT_EQ(actions.open[0].port_path, "/dev/ttyUSB0");
  EXPECT_EQ(actions.open[0].shape, DefaultShape(WidgetKind::kEnttecPro));
  monitor.OnOpened("0403:6001:EN1:0", absl::OkStatus());
  const DeviceEntry& pro = Device(monitor, 0);
  EXPECT_EQ(pro.kind, "enttec-pro");
  EXPECT_EQ(pro.confidence, "probed");
  ASSERT_THAT(pro.ports, SizeIs(1));
  EXPECT_EQ(pro.ports[0].universe, 3);
  EXPECT_EQ(pro.ports[0].state, PortState::kReady);
  const uint32_t port_id = pro.ports[0].port_id;

  actions = monitor.OnScan({});
  EXPECT_THAT(actions.close, ElementsAre("0403:6001:EN1:0"));
  EXPECT_EQ(Device(monitor, 0).state, DeviceState::kGone);
  EXPECT_EQ(Device(monitor, 0).ports[0].state, PortState::kOffline);

  // Replugged on another port: probed and opened again, same port ID.
  UsbDeviceInfo moved = kPro;
  moved.port_path = "/dev/ttyUSB4";
  actions = monitor.OnScan({moved});
  ASSERT_THAT(actions.probe, SizeIs(1));
  actions = monitor.OnProbed("0403:6001:EN1:0", std::nullopt);
  ASSERT_THAT(actions.open, SizeIs(1));
  EXPECT_EQ(actions.open[0].port_path, "/dev/ttyUSB4");
  EXPECT_THAT(actions.open[0].port_ids, ElementsAre(port_id));
}

TEST(DeviceMonitorTest, UnconfiguredDevicesAreListedButNeverOpened) {
  DeviceMonitor monitor(Config({}));
  DeviceMonitor::Actions actions = monitor.OnScan({kOpen, kArduino});
  EXPECT_THAT(actions.open, IsEmpty());
  EXPECT_THAT(actions.probe, IsEmpty());
  ASSERT_THAT(monitor.table().devices, SizeIs(2));
  const DeviceEntry& open = Device(monitor, 0);
  EXPECT_EQ(open.kind, "open-dmx");
  EXPECT_EQ(open.confidence, "candidate");
  ASSERT_THAT(open.ports, SizeIs(1));
  EXPECT_EQ(open.ports[0].state, PortState::kUnassigned);
  const DeviceEntry& arduino = Device(monitor, 1);
  EXPECT_EQ(arduino.kind, "");
  EXPECT_EQ(arduino.confidence, "unrecognised");
  EXPECT_THAT(arduino.ports, IsEmpty());

  // Unplugged unconfigured devices leave the table.
  monitor.OnScan({});
  EXPECT_THAT(monitor.table().devices, IsEmpty());
}

TEST(DeviceMonitorTest, TheOperatorCanDeclareAnUnrecognisedPort) {
  DeviceMonitor monitor(Config({"7563=open-dmx:9"}));
  const DeviceMonitor::Actions actions = monitor.OnScan({kArduino});
  ASSERT_THAT(actions.open, SizeIs(1));
  EXPECT_EQ(actions.open[0].shape.kind, WidgetKind::kOpenDmx);
  EXPECT_EQ(Device(monitor, 0).confidence, "identified");
}

TEST(DeviceMonitorTest, AnUnsupportedKindIsAnErrorOnItsPorts) {
  const UsbDeviceInfo vince =
      Usb({.vendor = 0x0403, .product = 0x6001}, "USB-DMX512 CONVERTER", "V1",
          "1-4", "/dev/ttyUSB2");
  DeviceMonitor monitor(Config({"V1=auto:1"}));
  EXPECT_THAT(monitor.OnScan({vince}).open, IsEmpty());
  EXPECT_EQ(Device(monitor, 0).ports[0].state, PortState::kError);
  EXPECT_EQ(Device(monitor, 0).ports[0].error,
            "no driver for Vince USB-DMX512 yet");
}

TEST(DeviceMonitorTest, OpenAndWriteFailures) {
  DeviceMonitor monitor(Config({"A600=auto:1"}));
  ASSERT_THAT(monitor.OnScan({kOpen}).open, SizeIs(1));
  monitor.OnOpened("0403:6001:A600:0", absl::PermissionDeniedError("dialout"));
  EXPECT_EQ(Device(monitor, 0).state, DeviceState::kNoAccess);
  EXPECT_EQ(Device(monitor, 0).error, "dialout");

  DeviceMonitor other(Config({"A600=auto:1"}));
  ASSERT_THAT(other.OnScan({kOpen}).open, SizeIs(1));
  other.OnOpened("0403:6001:A600:0", absl::OkStatus());
  other.OnFailed("0403:6001:A600:0", absl::UnavailableError("write failed"));
  EXPECT_EQ(Device(other, 0).ports[0].state, PortState::kError);
  EXPECT_EQ(Device(other, 0).ports[0].error, "write failed");
}

// A widget re-plugged between two scans, or opened before udev gave it its
// group, is still there at the next scan: it is opened again.
TEST(DeviceMonitorTest, AFailedDeviceStillPluggedInIsOpenedAgain) {
  DeviceMonitor monitor(Config({"A600=auto:1"}));
  ASSERT_THAT(monitor.OnScan({kOpen}).open, SizeIs(1));
  monitor.OnOpened("0403:6001:A600:0", absl::PermissionDeniedError("dialout"));
  EXPECT_THAT(monitor.OnScan({kOpen}).open, SizeIs(1));
  monitor.OnOpened("0403:6001:A600:0", absl::OkStatus());
  EXPECT_EQ(Device(monitor, 0).state, DeviceState::kPresent);
  EXPECT_THAT(monitor.OnScan({kOpen}).open, IsEmpty());  // open: left alone

  monitor.OnFailed("0403:6001:A600:0", absl::UnavailableError("write failed"));
  EXPECT_THAT(monitor.OnScan({kOpen}).open, SizeIs(1));
  monitor.OnFailed("0403:6001:A600:0", absl::UnavailableError("write failed"));
  const DeviceMonitor::Actions gone = monitor.OnScan({});
  EXPECT_THAT(gone.open, IsEmpty());
  EXPECT_EQ(Device(monitor, 0).state, DeviceState::kGone);
}

TEST(DeviceMonitorTest, TheVersionChangesOnlyWithTheTable) {
  DeviceMonitor monitor(Config({}));
  monitor.OnScan({kOpen});
  const uint64_t version = monitor.table().version;
  EXPECT_GT(version, 0u);
  monitor.OnScan({kOpen});
  EXPECT_EQ(monitor.table().version, version);
  monitor.OnScan({});
  EXPECT_GT(monitor.table().version, version);
}

TEST(DeviceMonitorTest, ASocketKeyedAssignmentAlwaysWarns) {
  const UsbDeviceInfo no_serial =
      Usb({.vendor = 0x0403, .product = 0x6001}, "FT232R USB UART", "", "1-2",
          "/dev/ttyUSB1");
  DeviceMonitor monitor(Config({"@1-2=open-dmx:1"}));
  ASSERT_THAT(monitor.OnScan({no_serial}).open, SizeIs(1));
  EXPECT_FALSE(Device(monitor, 0).by_serial);
  EXPECT_THAT(monitor.table().warnings,
              ElementsAre(Field(&IdentityWarning::kind,
                                IdentityWarningKind::kSocketKeyed)));

  // Unplugged from 1-2 and plugged into 1-5: probably moved.
  UsbDeviceInfo moved = no_serial;
  moved.location = "1-5";
  EXPECT_THAT(monitor.OnScan({moved}).open, IsEmpty());
  ASSERT_THAT(monitor.table().warnings, SizeIs(1));
  EXPECT_EQ(monitor.table().warnings[0].kind, IdentityWarningKind::kMaybeMoved);
  EXPECT_THAT(monitor.table().warnings[0].devices,
              ElementsAre("0403:6001@1-2:0", "0403:6001@1-5:0"));
}

TEST(DeviceMonitorTest, ASharedSerialUnassignsBothDevicesAndWarns) {
  DeviceMonitor monitor(Config({"A600=open-dmx:1"}));
  ASSERT_THAT(monitor.OnScan({kOpen}).open, SizeIs(1));
  UsbDeviceInfo clone = kOpen;
  clone.location = "1-6";
  clone.port_path = "/dev/ttyUSB7";
  const DeviceMonitor::Actions actions = monitor.OnScan({kOpen, clone});
  EXPECT_THAT(actions.close, ElementsAre("0403:6001:A600:0"));
  EXPECT_THAT(actions.open, IsEmpty());
  ASSERT_THAT(monitor.table().warnings, SizeIs(1));
  EXPECT_EQ(monitor.table().warnings[0].kind,
            IdentityWarningKind::kSerialShared);
  EXPECT_THAT(monitor.table().warnings[0].devices, SizeIs(2));
}

// A SERIAL address names an output by its number: the outputs with a universe
// keep theirs whatever else is plugged in or out.
TEST(DeviceMonitorTest, ConfiguredOutputsKeepTheirNumbers) {
  const UsbDeviceInfo first =
      Usb({.vendor = 0x0403, .product = 0x6001}, "DMX USB PRO", "EN100", "1-4",
          "/dev/ttyUSB4");
  DeviceMonitor monitor(Config({"EN1=enttec-pro:3", "EN2=enttec-pro:4"}));
  const auto numbers = [&monitor] {
    std::map<std::string, uint32_t> result;
    for (const DeviceEntry& device : monitor.table().devices) {
      for (const DmxPortEntry& port : device.ports) {
        result[device.serial] = port.number;
      }
    }
    return result;
  };
  UsbDeviceInfo second = kPro;
  second.serial = "EN2";
  second.location = "1-5";
  second.port_path = "/dev/ttyUSB5";

  // EN1 is not there yet: its number stays free.
  (void)monitor.OnScan({second});
  (void)monitor.OnProbed("0403:6001:EN2:0", std::nullopt);
  EXPECT_THAT(numbers(), ElementsAre(Pair("EN2", 1)));
  (void)monitor.OnScan({second, first});
  (void)monitor.OnProbed("0403:6001:EN100:0", std::nullopt);
  EXPECT_THAT(numbers(), ElementsAre(Pair("EN100", 2), Pair("EN2", 1)));
  (void)monitor.OnScan({second, first, kPro});
  (void)monitor.OnProbed("0403:6001:EN1:0", std::nullopt);
  EXPECT_THAT(numbers(),
              ElementsAre(Pair("EN1", 0), Pair("EN100", 2), Pair("EN2", 1)));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
