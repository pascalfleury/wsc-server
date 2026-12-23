#ifndef WSC_SERVER_SRC_USB_DMX_DEVICE_MONITOR_H_
#define WSC_SERVER_SRC_USB_DMX_DEVICE_MONITOR_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/catalog.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/hal/usb_device_info.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/usb_dmx_config.h"

namespace wsc_server::usb_dmx {

// The discovery logic: turns scans and probe results into the device table,
// and says which devices to probe, open and close. No threads, no timers, no
// OS calls: UsbDmxService runs it on its thread and does the I/O.
class DeviceMonitor {
 public:
  struct Open {
    DeviceKey key;
    std::string port_path;
    DeviceShape shape;
    std::vector<uint32_t> port_ids;  // one per output
    UsbId id;
    bool rdm = true;                             // DeviceAssignment::rdm
    std::chrono::milliseconds rdm_timeout{100};  // and its rdm_timeout
  };
  struct Actions {
    std::vector<KeyedDevice> probe;  // open, ProbeDmxKing(), OnProbed()
    std::vector<Open> open;          // open, start a driver, OnOpened()
    std::vector<DeviceKey> close;    // stop the driver
  };

  explicit DeviceMonitor(UsbDmxConfig config) : config_(std::move(config)) {}

  // One scan of the bus.
  Actions OnScan(std::vector<UsbDeviceInfo> scan);
  // The result of a probe the monitor asked for.
  Actions OnProbed(const DeviceKey& key,
                   const std::optional<DmxKingInfo>& info);
  // The result of opening a device the monitor asked to open.
  void OnOpened(const DeviceKey& key, const absl::Status& status);
  // A driver's write error; the driver has stopped.
  void OnFailed(const DeviceKey& key, const absl::Status& status);

  [[nodiscard]] const DeviceTable& table() const { return table_; }

 private:
  struct Tracked {
    KeyedDevice device;
    std::optional<DeviceAssignment> assignment;
    std::optional<Classification> classification;
    std::optional<DeviceShape> shape;  // known once identified or probed
    bool probed = false;
    DeviceState state = DeviceState::kPresent;
    bool open = false;  // a driver runs
    std::string error;
  };

  void Add(const KeyedDevice& device, Actions& actions);
  void MaybeOpen(Tracked& tracked, Actions& actions);
  uint32_t PortId(const DeviceKey& key, uint8_t index);
  void Publish();
  DeviceEntry Entry(const Tracked& tracked);
  [[nodiscard]] std::vector<IdentityWarning> Warnings() const;

  const UsbDmxConfig config_;
  std::vector<KeyedDevice> last_scan_;
  std::map<DeviceKey, Tracked> devices_;  // ordered: the table order
  absl::flat_hash_map<std::pair<DeviceKey, uint8_t>, uint32_t> port_ids_;
  uint32_t next_port_id_ = 1;
  DeviceTable table_;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_DEVICE_MONITOR_H_
