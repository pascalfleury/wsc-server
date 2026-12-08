#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_MACOS_IOKIT_SCANNER_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_MACOS_IOKIT_SCANNER_H_

#include <vector>

#include "absl/status/statusor.h"
#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

// The USB serial ports in the IOKit registry: each IOSerialBSDClient's
// callout device (/dev/cu.*), with the USB properties of its parents.
class IoKitScanner final : public DeviceScanner {
 public:
  absl::StatusOr<std::vector<UsbDeviceInfo>> Scan() override;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_MACOS_IOKIT_SCANNER_H_
