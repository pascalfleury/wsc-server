#include "src/usb_dmx/backend/linux/sysfs_scanner.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "absl/strings/str_cat.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

namespace fs = std::filesystem;

class SysfsScannerTest : public testing::Test {
 protected:
  void SetUp() override {
    root_ = fs::path(testing::TempDir()) /
            absl::StrCat(
                "sysfs_",
                testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root_);
    fs::create_directories(root_ / "class" / "tty");
  }
  void TearDown() override { fs::remove_all(root_); }

  static void Write(const fs::path& file, const std::string& text) {
    std::ofstream(file) << text << "\n";
  }

  // A USB device at <bus path> with the given attributes; returns its dir.
  fs::path UsbDevice(const std::string& path, const std::string& vid,
                     const std::string& pid, const std::string& product,
                     const std::string& serial) {
    const fs::path dir = root_ / "devices" / "pci0000:00" / "usb1" / path;
    fs::create_directories(dir);
    Write(dir / "idVendor", vid);
    Write(dir / "idProduct", pid);
    Write(dir / "manufacturer", "Maker");
    Write(dir / "product", product);
    if (!serial.empty()) Write(dir / "serial", serial);
    return dir;
  }

  // Interface <n> of a device, with a tty; `usb_serial` puts the tty one
  // directory below the interface, as ftdi_sio does (cdc_acm does not).
  void Tty(const fs::path& device, int n, const std::string& tty,
           bool usb_serial) {
    const fs::path interface =
        device / absl::StrCat(device.filename().string(), ":1.", n);
    fs::create_directories(interface);
    Write(interface / "bInterfaceNumber", absl::StrCat("0", n));
    fs::path target = interface;
    if (usb_serial) {
      target = interface / tty;
      fs::create_directories(target);
    }
    fs::create_directories(root_ / "class" / "tty" / tty);
    fs::create_directory_symlink(target,
                                 root_ / "class" / "tty" / tty / "device");
  }

  fs::path root_;
};

TEST_F(SysfsScannerTest, ListsUsbSerialPortsWithTheirDescriptors) {
  Tty(UsbDevice("1-1", "0403", "6001", "DMX USB PRO", "EN123456"), 0, "ttyUSB0",
      true);
  Tty(UsbDevice("1-2", "1fc9", "0094", "ultraDMX MAX", "1234"), 0, "ttyACM0",
      false);
  // A tty that is not on USB.
  fs::create_directories(root_ / "devices" / "platform" / "serial8250" /
                         "ttyS0");
  fs::create_directories(root_ / "class" / "tty" / "ttyS0");
  fs::create_directory_symlink(
      root_ / "devices" / "platform" / "serial8250" / "ttyS0",
      root_ / "class" / "tty" / "ttyS0" / "device");

  const auto scan = SysfsScanner(root_, "/dev").Scan();
  ASSERT_TRUE(scan.ok()) << scan.status();
  ASSERT_EQ(scan->size(), 2u);
  const UsbDeviceInfo& acm = (*scan)[0];
  EXPECT_EQ(acm.port_path, "/dev/ttyACM0");
  EXPECT_EQ(acm.id, (UsbId{0x1FC9, 0x0094}));
  EXPECT_EQ(acm.product, "ultraDMX MAX");
  const UsbDeviceInfo& ftdi = (*scan)[1];
  EXPECT_EQ(ftdi.port_path, "/dev/ttyUSB0");
  EXPECT_EQ(ftdi.id, (UsbId{0x0403, 0x6001}));
  EXPECT_EQ(ftdi.manufacturer, "Maker");
  EXPECT_EQ(ftdi.serial, "EN123456");
  EXPECT_EQ(ftdi.location, "1-1");
  EXPECT_EQ(ftdi.interface_number, 0);
}

TEST_F(SysfsScannerTest, OneEntryPerInterfaceOfAMultiPortChip) {
  const fs::path ft4232 = UsbDevice("1-3.4", "0403", "6011", "Quad", "FT4");
  for (int i = 0; i < 4; ++i) {
    Tty(ft4232, i, absl::StrCat("ttyUSB", i), true);
  }
  const auto scan = SysfsScanner(root_).Scan();
  ASSERT_TRUE(scan.ok());
  ASSERT_EQ(scan->size(), 4u);
  EXPECT_EQ((*scan)[3].interface_number, 3);
  EXPECT_EQ((*scan)[3].location, "1-3.4");
}

TEST_F(SysfsScannerTest, ADeviceWithoutASerialNumber) {
  Tty(UsbDevice("2-1", "1a86", "7523", "USB Serial", ""), 0, "ttyUSB0", true);
  const auto scan = SysfsScanner(root_).Scan();
  ASSERT_TRUE(scan.ok());
  ASSERT_EQ(scan->size(), 1u);
  EXPECT_EQ((*scan)[0].serial, "");
}

TEST_F(SysfsScannerTest, NoTtyClassIsAnError) {
  EXPECT_FALSE(SysfsScanner(root_ / "missing").Scan().ok());
}

}  // namespace
}  // namespace wsc_server::usb_dmx
