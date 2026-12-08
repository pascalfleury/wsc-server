#ifndef WSC_SERVER_SRC_USB_DMX_DEVICE_KEY_H_
#define WSC_SERVER_SRC_USB_DMX_DEVICE_KEY_H_

#include <string>
#include <vector>

#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

struct KeyedDevice {
  UsbDeviceInfo info;
  DeviceKey key;
  bool by_serial = true;  // false: keyed by USB socket; the monitor warns
  friend bool operator==(const KeyedDevice&, const KeyedDevice&) = default;
};

// Keys each device by its serial number, except devices whose serial is
// empty or shared with another device in the same scan, which are keyed by
// USB socket. Keeps the scan order.
std::vector<KeyedDevice> AssignKeys(std::vector<UsbDeviceInfo> scan);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_DEVICE_KEY_H_
