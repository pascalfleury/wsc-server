#include "src/usb_dmx/device_key.h"

#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/strings/str_cat.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

DeviceKey SerialKey(const UsbDeviceInfo& info) {
  return absl::StrCat(ToString(info.id), ":", info.serial, ":",
                      info.interface_number);
}

DeviceKey SocketKey(const UsbDeviceInfo& info) {
  return absl::StrCat(ToString(info.id), "@", info.location, ":",
                      info.interface_number);
}

}  // namespace

std::vector<KeyedDevice> AssignKeys(std::vector<UsbDeviceInfo> scan) {
  absl::flat_hash_map<DeviceKey, int> uses;
  for (const UsbDeviceInfo& info : scan) {
    if (!info.serial.empty()) ++uses[SerialKey(info)];
  }
  std::vector<KeyedDevice> keyed;
  keyed.reserve(scan.size());
  for (UsbDeviceInfo& info : scan) {
    const bool by_serial = !info.serial.empty() && uses[SerialKey(info)] == 1;
    DeviceKey key = by_serial ? SerialKey(info) : SocketKey(info);
    keyed.push_back({.info = std::move(info),
                     .key = std::move(key),
                     .by_serial = by_serial});
  }
  return keyed;
}

}  // namespace wsc_server::usb_dmx
