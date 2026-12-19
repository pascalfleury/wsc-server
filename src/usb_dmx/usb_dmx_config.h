#ifndef WSC_SERVER_SRC_USB_DMX_USB_DMX_CONFIG_H_
#define WSC_SERVER_SRC_USB_DMX_USB_DMX_CONFIG_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {

// What the node configuration says about one device (D-36).
struct DeviceAssignment {
  // A USB serial number, "@<location>" for a device keyed by USB socket, or
  // a whole DeviceKey (needed for the other interfaces of a multi-port chip).
  std::string device;
  std::optional<WidgetKind> kind;   // nullopt: the detected kind ("auto")
  std::vector<uint16_t> universes;  // output n plays universes[n]
  bool rdm = true;                  // false: no RDM on its outputs
  std::chrono::milliseconds rdm_timeout{100};  // RdmHooks::answer_timeout
  friend bool operator==(const DeviceAssignment&,
                         const DeviceAssignment&) = default;
};

struct UsbDmxConfig {
  std::vector<DeviceAssignment> devices;
};

// "<device>=<kind>:<universe>[+<universe>...]", e.g. "EN123456=auto:3+4" or
// "@1-1.2=open-dmx:5".
absl::StatusOr<DeviceAssignment> ParseDeviceAssignment(std::string_view text);

// Whether `assignment` names `device`. A serial number or a location names
// interface 0; a serial number only a device keyed by it.
bool Names(const DeviceAssignment& assignment, const KeyedDevice& device);

// Whether `assignment` names its device by USB socket.
inline bool BySocket(const DeviceAssignment& assignment) {
  return assignment.device.starts_with('@');
}

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_USB_DMX_CONFIG_H_
