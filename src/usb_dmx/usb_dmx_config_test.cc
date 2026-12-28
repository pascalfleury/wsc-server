#include "src/usb_dmx/usb_dmx_config.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;

TEST(ParseDeviceAssignmentTest, SerialKindAndUniverses) {
  const auto a = ParseDeviceAssignment("EN123456=enttec-pro-mk2:3+4");
  ASSERT_TRUE(a.ok()) << a.status();
  EXPECT_EQ(a->device, "EN123456");
  EXPECT_EQ(a->kind, WidgetKind::kEnttecProMk2);
  EXPECT_THAT(a->universes, ElementsAre(3, 4));
}

TEST(ParseDeviceAssignmentTest, AutoKindAndSocketOrKeyDevices) {
  const auto a = ParseDeviceAssignment("@1-1.2=auto:5");
  ASSERT_TRUE(a.ok());
  EXPECT_EQ(a->device, "@1-1.2");
  EXPECT_FALSE(a->kind.has_value());
  const auto key = ParseDeviceAssignment("0403:6011:FT4:2=open-dmx:7");
  ASSERT_TRUE(key.ok()) << key.status();
  EXPECT_EQ(key->device, "0403:6011:FT4:2");
}

TEST(ParseDeviceAssignmentTest, Rejects) {
  for (const char* text :
       {"", "EN1", "EN1=auto", "=auto:1", "@=auto:1", "EN1=dongle:1",
        "EN1=auto:", "EN1=auto:1+x", "EN1=auto:65536"}) {
    EXPECT_FALSE(ParseDeviceAssignment(text).ok()) << text;
  }
}

TEST(ParseDeviceAssignmentTest, TheErrorNamesEveryWayToNameADevice) {
  EXPECT_THAT(ParseDeviceAssignment("EN1").status().message(),
              testing::HasSubstr("<serial|@location|key>="));
}

KeyedDevice Device(const char* serial, const char* location, bool by_serial,
                   uint8_t interface_number = 0) {
  KeyedDevice device;
  device.info.serial = serial;
  device.info.location = location;
  device.info.interface_number = interface_number;
  device.by_serial = by_serial;
  device.key = "0403:6011:FT4:2";
  return device;
}

TEST(NamesTest, BySerialLocationOrKey) {
  const DeviceAssignment serial{.device = "EN1", .kind = {}, .universes = {1}};
  const DeviceAssignment socket{.device = "@1-2", .kind = {}, .universes = {1}};
  const DeviceAssignment key{
      .device = "0403:6011:FT4:2", .kind = {}, .universes = {1}};
  EXPECT_TRUE(Names(serial, Device("EN1", "1-1", true)));
  EXPECT_FALSE(Names(serial, Device("EN1", "1-1", false)));  // shared serial
  EXPECT_TRUE(Names(socket, Device("EN1", "1-2", false)));
  EXPECT_TRUE(Names(socket, Device("EN1", "1-2", true)));
  EXPECT_FALSE(Names(socket, Device("", "1-3", false)));
  EXPECT_FALSE(Names(serial, Device("EN1", "1-1", true, 1)));  // interface 1
  EXPECT_TRUE(Names(key, Device("FT4", "1-1", true, 2)));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
