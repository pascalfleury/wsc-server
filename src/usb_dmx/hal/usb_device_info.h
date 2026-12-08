#ifndef WSC_SERVER_SRC_USB_DMX_HAL_USB_DEVICE_INFO_H_
#define WSC_SERVER_SRC_USB_DMX_HAL_USB_DEVICE_INFO_H_

#include <cstdint>
#include <string>

#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server::usb_dmx {

enum class Access : uint8_t { kSerialPort, kVendorUsb };

// What a scan reports for one USB interface that could carry DMX. Strings are
// the USB descriptor strings as the OS reports them (may be empty).
struct UsbDeviceInfo {
  UsbId id;
  std::string manufacturer;
  std::string product;
  std::string serial;
  std::string location;  // USB device path, e.g. "1-1.2"; stable per socket
  uint8_t interface_number =
      0;  // FT2232 / FT4232: one serial port per interface
  Access access = Access::kSerialPort;
  std::string port_path;  // /dev/ttyUSB0, /dev/cu.usbserial-A6008XYZ, COM5
  friend bool operator==(const UsbDeviceInfo&, const UsbDeviceInfo&) = default;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_HAL_USB_DEVICE_INFO_H_
