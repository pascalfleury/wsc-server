#include "src/usb_dmx/backend/windows/setupapi_scanner.h"

#include "gtest/gtest.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

TEST(ParseUsbIdsTest, GenericDriverInterfaces) {
  UsbDeviceInfo info;
  ASSERT_TRUE(
      ParseUsbIds("USB\\VID_1FC9&PID_0094&MI_01\\6&2B0&0&0001", "", info));
  EXPECT_EQ(info.id, (UsbId{0x1FC9, 0x0094}));
  EXPECT_EQ(info.interface_number, 1);
  ASSERT_TRUE(
      ParseUsbIds("USB\\VID_0403&PID_6001\\EN123456", "EN123456", info));
  EXPECT_EQ(info.interface_number, 0);
}

TEST(ParseUsbIdsTest, FtdiDriverChannels) {
  UsbDeviceInfo info;
  ASSERT_TRUE(
      ParseUsbIds("FTDIBUS\\VID_0403+PID_6011+FT4XYZC\\0000", "FT4XYZ", info));
  EXPECT_EQ(info.id, (UsbId{0x0403, 0x6011}));
  EXPECT_EQ(info.interface_number, 2);
  // A single-port chip: FTDI appends "A" too.
  ASSERT_TRUE(ParseUsbIds("FTDIBUS\\VID_0403+PID_6001+A600XYZA\\0000",
                          "A600XYZ", info));
  EXPECT_EQ(info.interface_number, 0);
}

TEST(ParseUsbIdsTest, RejectsNonUsb) {
  UsbDeviceInfo info;
  EXPECT_FALSE(ParseUsbIds("ACPI\\PNP0501\\1", "", info));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
