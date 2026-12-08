#include "src/usb_dmx/backend/backend.h"

#include <memory>

#include "src/usb_dmx/backend/windows/setupapi_scanner.h"
#include "src/usb_dmx/backend/windows/win32_serial_port.h"

namespace wsc_server::usb_dmx {

std::unique_ptr<DeviceScanner> MakeDeviceScanner() {
  return std::make_unique<SetupApiScanner>();
}

std::unique_ptr<SerialPortOpener> MakeSerialPortOpener() {
  return std::make_unique<Win32SerialPortOpener>();
}

}  // namespace wsc_server::usb_dmx
