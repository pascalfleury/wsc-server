#include "src/usb_dmx/backend/backend.h"

#include <memory>

#include "src/usb_dmx/backend/linux/sysfs_scanner.h"
#include "src/usb_dmx/backend/linux/termios2_serial_port.h"

namespace wsc_server::usb_dmx {

std::unique_ptr<DeviceScanner> MakeDeviceScanner() {
  return std::make_unique<SysfsScanner>();
}

std::unique_ptr<SerialPortOpener> MakeSerialPortOpener() {
  return std::make_unique<Termios2SerialPortOpener>();
}

}  // namespace wsc_server::usb_dmx
