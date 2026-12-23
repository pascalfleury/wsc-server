#ifndef WSC_SERVER_SRC_USB_DMX_API_DEVICE_LIST_H_
#define WSC_SERVER_SRC_USB_DMX_API_DEVICE_LIST_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/usb_dmx/api/usb_id.h"

// The public listing of USB DMX devices: hardware-neutral, strings and enums
// only. The config API (phase 7) and DISCOVER (phase 10b) expose it.
namespace wsc_server::usb_dmx {

// "<vid>:<pid>:<serial>:<interface>", or "<vid>:<pid>@<location>:<interface>"
// for a device keyed by USB socket (D-36).
using DeviceKey = std::string;

enum class PortState : uint8_t {
  kUnassigned,  // no universe configured: never written
  kReady,       // open, waiting for frames
  kOffline,     // the device is unplugged
  kError,       // the last write failed; see DmxPortEntry::error
};

enum class DeviceState : uint8_t {
  kPresent,
  kProbing,   // asking a DMXKing / Enttec device what it is
  kGone,      // unplugged; kept because a universe is configured for it
  kNoAccess,  // the OS refuses to open it
};

struct DmxPortEntry {
  uint32_t port_id = 0;  // unique for the process; same again on replug
  uint8_t index = 0;     // 0 = first DMX output of the device
  // Counts the outputs of all devices from 0: first those that the
  // configuration gives a universe, in its order and whether plugged in or
  // not, then the others in the table's order. What a SERIAL address names
  // (USB_DMX.org, Addressing).
  uint32_t number = 0;
  std::optional<uint16_t> universe;  // nullopt: kUnassigned
  PortState state = PortState::kUnassigned;
  std::string error;  // last error, empty when none
  friend bool operator==(const DmxPortEntry&, const DmxPortEntry&) = default;
};

struct DeviceEntry {
  DeviceKey key;
  bool by_serial = true;  // false: keyed by USB socket
  UsbId id;
  std::string manufacturer;
  std::string product;
  std::string serial;
  std::string port_path;
  std::string kind;        // WidgetTraits::api_name; empty when unrecognised
  std::string confidence;  // identified | probed | candidate | unrecognised
  DeviceState state = DeviceState::kPresent;
  std::string error;  // e.g. why the OS refused access
  std::vector<DmxPortEntry> ports;
  friend bool operator==(const DeviceEntry&, const DeviceEntry&) = default;
};

enum class IdentityWarningKind : uint8_t {
  kSocketKeyed,   // a universe is assigned by USB socket
  kMaybeMoved,    // a socket-keyed device seems to have moved socket
  kSerialShared,  // two devices report the same serial number
};

struct IdentityWarning {
  IdentityWarningKind kind;
  std::vector<DeviceKey> devices;
  std::string message;
  friend bool operator==(const IdentityWarning&,
                         const IdentityWarning&) = default;
};

struct DeviceList {
  uint64_t version = 0;  // bumped on every change
  std::vector<DeviceEntry> devices;
  std::vector<IdentityWarning> warnings;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_API_DEVICE_LIST_H_
