#ifndef WSC_SERVER_SRC_USB_DMX_USB_DMX_SERVICE_H_
#define WSC_SERVER_SRC_USB_DMX_USB_DMX_SERVICE_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "src/rdm/rdm.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/device_monitor.h"
#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/port_driver.h"
#include "src/usb_dmx/usb_dmx_config.h"

namespace wsc_server::usb_dmx {

// Who wants RDM on the ports. The callbacks run on any thread, also several
// at a time.
struct RdmListener {
  rdm::Uid controller;  // what the server sends as
  // The answer of a device to a GET or SET, without the start code.
  std::function<void(uint32_t port_id, std::vector<uint8_t> message)>
      on_message;
  // All the devices of the port, whenever they were checked; none once the
  // port is closed.
  std::function<void(uint32_t port_id, const UsbId& id,
                     std::vector<rdm::Uid> devices)>
      on_devices;
};

// Runs the DeviceMonitor on a thread of its own, since the system may take
// long to list, open or close a device: scans every second, probes on
// short-lived threads, opens a PortDriver per configured device, and serves
// the ports and the table to the output adapter (DmxPortDirectory). Sees the
// hardware only through the HAL interfaces it is given (D-33).
class UsbDmxService final : public DmxPortDirectory {
 public:
  UsbDmxService(DeviceScanner& scanner, SerialPortOpener& opener,
                UsbDmxConfig config,
                absl::Duration scan_interval = absl::Seconds(1));
  ~UsbDmxService() override;
  UsbDmxService(const UsbDmxService&) = delete;
  UsbDmxService& operator=(const UsbDmxService&) = delete;

  // Scans now, then every scan_interval; call once. Calls `on_table` with the
  // table after each change of it, on the service's thread.
  void Start(std::function<void(const DeviceTable&)> on_table = nullptr,
             std::optional<RdmListener> rdm = std::nullopt);
  // Closes the devices and ends the service's thread: no callback runs after
  // it. What the callbacks use must live until then. The destructor does it
  // too.
  void Stop();

  // Thread-safe.
  [[nodiscard]] std::vector<std::shared_ptr<DmxPort>> Find(
      const PortSelector& selector) const override;
  [[nodiscard]] DeviceTable Table() const override;
  void SendRdm(uint32_t port_id, std::vector<uint8_t> message) override;

 private:
  class Port;
  struct Route {
    UsbId id;
    uint16_t universe;
    uint32_t number;  // DmxPortEntry::number
    std::shared_ptr<Port> port;
  };

  void Scan();
  void Apply(const DeviceMonitor::Actions& actions);
  void Probe(const KeyedDevice& device);
  void OpenDevice(const DeviceMonitor::Open& open);
  void CloseDevice(const DeviceKey& key);
  void Publish();
  std::shared_ptr<Port> PortFor(uint32_t port_id);

  asio::io_context io_;  // of the service's thread
  asio::executor_work_guard<asio::io_context::executor_type> work_ =
      asio::make_work_guard(io_);
  asio::steady_timer timer_{io_};
  DeviceScanner& scanner_;
  SerialPortOpener& opener_;
  const absl::Duration scan_interval_;
  std::optional<RdmListener> rdm_;  // set by Start(), then fixed

  // On the service's thread.
  std::function<void(const DeviceTable&)> on_table_;
  DeviceMonitor monitor_;
  uint64_t published_version_ = 0;
  std::map<uint32_t, std::shared_ptr<Port>> ports_;  // kept across replugs
  // Stamps each probe and driver, so that the answer or error of one that was
  // replaced is ignored (thread ids and addresses are reused).
  uint64_t generation_ = 0;
  struct Driver {
    uint64_t generation;
    std::unique_ptr<PortDriver> driver;
  };
  std::map<DeviceKey, Driver> drivers_;
  struct OpenPorts {
    UsbId id;
    std::vector<uint32_t> port_ids;
  };
  std::map<DeviceKey, OpenPorts> device_ports_;
  struct ProbeThread {
    uint64_t generation;
    std::jthread thread;
  };
  std::map<DeviceKey, ProbeThread> probes_;
  // Probes replaced by a replug's, by generation, until their result comes.
  std::map<uint64_t, std::jthread> replaced_probes_;

  // What other threads see.
  mutable absl::Mutex mu_;
  DeviceTable table_ ABSL_GUARDED_BY(mu_);
  std::vector<Route> routes_ ABSL_GUARDED_BY(mu_);

  std::jthread thread_;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_USB_DMX_SERVICE_H_
