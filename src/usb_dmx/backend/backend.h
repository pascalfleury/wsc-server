#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_BACKEND_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_BACKEND_H_

#include <memory>

#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/serial_port.h"

// The OS backend, one implementation per OS picked by CMake (D-33). Only the
// composition roots (src/core/app.cc, tools/usb_dmx_list) call these.
namespace wsc_server::usb_dmx {

std::unique_ptr<DeviceScanner> MakeDeviceScanner();
std::unique_ptr<SerialPortOpener> MakeSerialPortOpener();

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_BACKEND_H_
