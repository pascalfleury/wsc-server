#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_SETUPAPI_SCANNER_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_SETUPAPI_SCANNER_H_

#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

// The present COM ports whose device sits on USB, through SetupAPI and the
// configuration manager.
class SetupApiScanner final : public DeviceScanner {
 public:
  absl::StatusOr<std::vector<UsbDeviceInfo>> Scan() override;
};

// Reads the USB ID and the interface number out of a COM port's instance ID:
// "USB\VID_0403&PID_6011&MI_01\..." (the generic driver) or
// "FTDIBUS\VID_0403+PID_6011+<serial>B\0000" (FTDI's, channel B is
// interface 1). False when it has no VID and PID.
bool ParseUsbIds(std::string_view id, std::string_view serial,
                 UsbDeviceInfo& info);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_WINDOWS_SETUPAPI_SCANNER_H_
