#include "src/usb_dmx/device_key.h"

#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;

UsbDeviceInfo Ftdi(const char* serial, const char* location,
                   uint8_t interface_number = 0) {
  UsbDeviceInfo info;
  info.id = {.vendor = 0x0403, .product = 0x6001};
  info.serial = serial;
  info.location = location;
  info.interface_number = interface_number;
  return info;
}

TEST(AssignKeysTest, KeysByVendorProductSerialAndInterface) {
  const std::vector<KeyedDevice> keyed = AssignKeys({Ftdi("EN123456", "1-1")});
  ASSERT_EQ(keyed.size(), 1u);
  EXPECT_EQ(keyed[0].key, "0403:6001:EN123456:0");
  EXPECT_TRUE(keyed[0].by_serial);
}

TEST(AssignKeysTest, NoSerialMeansKeyedBySocket) {
  const std::vector<KeyedDevice> keyed = AssignKeys({Ftdi("", "1-1.2")});
  ASSERT_EQ(keyed.size(), 1u);
  EXPECT_EQ(keyed[0].key, "0403:6001@1-1.2:0");
  EXPECT_FALSE(keyed[0].by_serial);
}

TEST(AssignKeysTest, ASharedSerialPutsBothDevicesOnSocketKeys) {
  EXPECT_THAT(AssignKeys({Ftdi("A50285BI", "1-1"), Ftdi("A50285BI", "1-2"),
                          Ftdi("EN1", "1-3")}),
              ElementsAre(Field(&KeyedDevice::key, "0403:6001@1-1:0"),
                          Field(&KeyedDevice::key, "0403:6001@1-2:0"),
                          Field(&KeyedDevice::key, "0403:6001:EN1:0")));
}

TEST(AssignKeysTest, InterfacesOfOneChipShareTheSerialButNotTheKey) {
  EXPECT_THAT(AssignKeys({Ftdi("FT4232", "1-1", 0), Ftdi("FT4232", "1-1", 1)}),
              ElementsAre(Field(&KeyedDevice::key, "0403:6001:FT4232:0"),
                          Field(&KeyedDevice::key, "0403:6001:FT4232:1")));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
