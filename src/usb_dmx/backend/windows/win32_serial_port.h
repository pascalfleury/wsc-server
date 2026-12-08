#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_WIN32_SERIAL_PORT_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_WIN32_SERIAL_PORT_H_

#include <memory>
#include <string_view>

#include "absl/status/statusor.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {

// Opens \\.\COMn exclusively with the Win32 communications API.
class Win32SerialPortOpener final : public SerialPortOpener {
 public:
  absl::StatusOr<std::unique_ptr<SerialPort>> Open(
      std::string_view port_path) override;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_WIN32_SERIAL_PORT_H_
