#ifndef WSC_SERVER_SRC_USB_DMX_HAL_DEVICE_SCANNER_H_
#define WSC_SERVER_SRC_USB_DMX_HAL_DEVICE_SCANNER_H_

#include <vector>

#include "absl/status/statusor.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

// Discovery: what is plugged in right now. The only OS-specific part of
// detection; everything after the scan is portable logic.
class DeviceScanner {
 public:
  virtual ~DeviceScanner() = default;
  // Every USB serial port (and later every vendor-class device we may know).
  // Fast, a few ms: called once a second.
  virtual absl::StatusOr<std::vector<UsbDeviceInfo>> Scan() = 0;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_HAL_DEVICE_SCANNER_H_
