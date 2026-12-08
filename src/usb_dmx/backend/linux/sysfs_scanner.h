#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_LINUX_SYSFS_SCANNER_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_LINUX_SYSFS_SCANNER_H_

#include <filesystem>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

// Lists the USB serial ports under <sys>/class/tty: every tty whose device
// sits in a USB interface, with the descriptor strings of its USB device.
// `sys` is a constructor argument so that tests run on a fake tree.
class SysfsScanner final : public DeviceScanner {
 public:
  explicit SysfsScanner(std::filesystem::path sys = "/sys",
                        std::filesystem::path dev = "/dev")
      : sys_(std::move(sys)), dev_(std::move(dev)) {}

  absl::StatusOr<std::vector<UsbDeviceInfo>> Scan() override;

 private:
  std::filesystem::path sys_;
  std::filesystem::path dev_;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_LINUX_SYSFS_SCANNER_H_
