#ifndef WSC_SERVER_SRC_USB_DMX_SCAN_DIFF_H_
#define WSC_SERVER_SRC_USB_DMX_SCAN_DIFF_H_

#include <span>
#include <vector>

#include "src/usb_dmx/device_key.h"

namespace wsc_server::usb_dmx {

struct ScanDiff {
  std::vector<KeyedDevice> added;
  std::vector<DeviceKey> removed;
};

// What changed between two scans. A device whose key stays but whose details
// change (replugged and given another port path) is removed and added again,
// so that its port is reopened.
ScanDiff Diff(std::span<const KeyedDevice> previous,
              std::span<const KeyedDevice> current);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_SCAN_DIFF_H_
