#include "src/usb_dmx/scan_diff.h"

#include <string>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/device_key.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;

KeyedDevice Device(std::string key, std::string port_path) {
  KeyedDevice device;
  device.info.port_path = std::move(port_path);
  device.key = std::move(key);
  return device;
}

TEST(ScanDiffTest, AddedAndRemoved) {
  const std::vector<KeyedDevice> before = {Device("a", "/dev/ttyUSB0"),
                                           Device("b", "/dev/ttyUSB1")};
  const std::vector<KeyedDevice> after = {Device("b", "/dev/ttyUSB1"),
                                          Device("c", "/dev/ttyACM0")};
  const ScanDiff diff = Diff(before, after);
  EXPECT_THAT(diff.added, ElementsAre(Field(&KeyedDevice::key, "c")));
  EXPECT_THAT(diff.removed, ElementsAre("a"));
}

TEST(ScanDiffTest, UnchangedScansGiveNothing) {
  const std::vector<KeyedDevice> scan = {Device("a", "/dev/ttyUSB0")};
  const ScanDiff diff = Diff(scan, scan);
  EXPECT_THAT(diff.added, IsEmpty());
  EXPECT_THAT(diff.removed, IsEmpty());
}

TEST(ScanDiffTest, SameKeyOnANewPathIsRemovedAndAddedAgain) {
  const std::vector<KeyedDevice> before = {Device("a", "/dev/ttyUSB0")};
  const std::vector<KeyedDevice> after = {Device("a", "/dev/ttyUSB3")};
  const ScanDiff diff = Diff(before, after);
  EXPECT_THAT(diff.removed, ElementsAre("a"));
  EXPECT_THAT(
      diff.added,
      ElementsAre(Field(&KeyedDevice::info,
                        Field(&UsbDeviceInfo::port_path, "/dev/ttyUSB3"))));
}

}  // namespace
}  // namespace wsc_server::usb_dmx
