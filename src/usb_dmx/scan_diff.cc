#include "src/usb_dmx/scan_diff.h"

#include <span>

#include "absl/container/flat_hash_map.h"
#include "src/usb_dmx/device_key.h"

namespace wsc_server::usb_dmx {

ScanDiff Diff(std::span<const KeyedDevice> previous,
              std::span<const KeyedDevice> current) {
  absl::flat_hash_map<DeviceKey, const KeyedDevice*> now;
  for (const KeyedDevice& device : current) now[device.key] = &device;
  absl::flat_hash_map<DeviceKey, const KeyedDevice*> before;
  for (const KeyedDevice& device : previous) before[device.key] = &device;

  ScanDiff diff;
  for (const KeyedDevice& device : previous) {
    const auto it = now.find(device.key);
    if (it == now.end() || *it->second != device) {
      diff.removed.push_back(device.key);
    }
  }
  for (const KeyedDevice& device : current) {
    const auto it = before.find(device.key);
    if (it == before.end() || *it->second != device) {
      diff.added.push_back(device);
    }
  }
  return diff;
}

}  // namespace wsc_server::usb_dmx
