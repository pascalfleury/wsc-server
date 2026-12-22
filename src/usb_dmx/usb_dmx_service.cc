#include "src/usb_dmx/usb_dmx_service.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "src/usb_dmx/probe.h"

namespace wsc_server::usb_dmx {

// One DMX output as the adapter sees it. It outlives replugs: the service
// attaches the driver of each new connection, and the last frame goes out
// again at once.
class UsbDmxService::Port final : public DmxPort {
 public:
  explicit Port(uint32_t id) : id_(id) {}

  [[nodiscard]] uint32_t id() const override { return id_; }
  [[nodiscard]] bool online() const override {
    const std::scoped_lock lock(mu_);
    return driver_ != nullptr;
  }

  absl::Status Send(std::span<const uint8_t> slots) override {
    const std::scoped_lock lock(mu_);
    last_size_ = std::min(slots.size(), last_.size());
    std::copy_n(slots.begin(), last_size_, last_.begin());
    if (driver_ == nullptr) {
      return absl::UnavailableError(
          absl::StrCat("USB DMX port ", id_, " is offline"));
    }
    driver_->Send(output_, slots);
    return absl::OkStatus();
  }

  void Release() override {
    const std::scoped_lock lock(mu_);
    last_size_ = 0;  // nothing to resend after a replug either
    if (driver_ != nullptr) driver_->Release(output_);
  }

  void SendRdm(std::vector<uint8_t> message) {
    const std::scoped_lock lock(mu_);
    if (driver_ != nullptr) driver_->SendRdm(output_, std::move(message));
  }

  void Attach(PortDriver* driver, size_t output) {
    const std::scoped_lock lock(mu_);
    driver_ = driver;
    output_ = output;
    if (driver_ != nullptr && last_size_ > 0) {
      driver_->Send(output_, std::span(last_).first(last_size_));
    }
  }

 private:
  const uint32_t id_;
  mutable std::mutex mu_;
  PortDriver* driver_ = nullptr;  // guarded by mu_
  size_t output_ = 0;
  std::array<uint8_t, 512> last_{};
  size_t last_size_ = 0;
};

UsbDmxService::UsbDmxService(const asio::any_io_executor& executor,
                             DeviceScanner& scanner, SerialPortOpener& opener,
                             UsbDmxConfig config, absl::Duration scan_interval,
                             std::optional<UsbRdm> rdm)
    : strand_(asio::make_strand(executor)),
      timer_(strand_),
      scanner_(scanner),
      opener_(opener),
      scan_interval_(scan_interval),
      rdm_(std::move(rdm)),
      monitor_(std::move(config)) {}

UsbDmxService::~UsbDmxService() {
  for (auto& [key, port_ids] : device_ports_) {
    for (const uint32_t id : port_ids) PortFor(id)->Attach(nullptr, 0);
  }
  drivers_.clear();  // stops the driver threads
  probes_.clear();   // joins the probes; their results are never handled
  replaced_probes_.clear();
}

void UsbDmxService::Start(std::function<void(const DeviceTable&)> on_table) {
  asio::post(strand_, [this, on_table = std::move(on_table)]() mutable {
    on_table_ = std::move(on_table);
    Scan();
  });
}

void UsbDmxService::Scan() {
  absl::StatusOr<std::vector<UsbDeviceInfo>> scan = scanner_.Scan();
  if (scan.ok()) {
    Apply(monitor_.OnScan(*std::move(scan)));
  } else {
    LOG_EVERY_N_SEC(WARNING, 60) << "USB DMX: scan failed: " << scan.status();
  }
  timer_.expires_after(absl::ToChronoNanoseconds(scan_interval_));
  timer_.async_wait([this](const asio::error_code& ec) {
    if (!ec) Scan();
  });
}

void UsbDmxService::Apply(const DeviceMonitor::Actions& actions) {
  for (const DeviceKey& key : actions.close) CloseDevice(key);
  for (const KeyedDevice& device : actions.probe) Probe(device);
  for (const DeviceMonitor::Open& open : actions.open) OpenDevice(open);
  Publish();
}

void UsbDmxService::Probe(const KeyedDevice& device) {
  // A probe of an earlier plug-in may still hang in its open: keep its
  // thread until its result comes, never wait for it here, on the strand.
  if (auto it = probes_.find(device.key); it != probes_.end()) {
    replaced_probes_.emplace(it->second.generation,
                             std::move(it->second.thread));
    probes_.erase(it);
  }
  const uint64_t generation = ++generation_;
  probes_[device.key] = {
      .generation = generation,
      .thread = std::jthread([this, device, generation] {
        std::optional<DmxKingInfo> info;
        if (absl::StatusOr<std::unique_ptr<SerialPort>> port =
                opener_.Open(device.info.port_path);
            port.ok()) {
          info = ProbeDmxKing(**port);
        }
        asio::post(strand_, [this, key = device.key, info = std::move(info),
                             generation] {
          const auto it = probes_.find(key);
          if (it == probes_.end() || it->second.generation != generation) {
            replaced_probes_.erase(generation);  // its thread is ending
            return;                              // replaced by a replug's probe
          }
          probes_.erase(it);
          Apply(monitor_.OnProbed(key, info));
        });
      })};
}

void UsbDmxService::OpenDevice(const DeviceMonitor::Open& open) {
  absl::StatusOr<std::unique_ptr<SerialPort>> port =
      opener_.Open(open.port_path);
  if (!port.ok()) {
    monitor_.OnOpened(open.key, port.status());
    return;
  }
  std::optional<RdmHooks> hooks;
  if (rdm_ && open.rdm) {
    hooks = {.controller = rdm_->controller,
             .on_message =
                 [this, ids = open.port_ids](size_t output,
                                             std::vector<uint8_t> message) {
                   rdm_->on_message(ids[output], std::move(message));
                 },
             .on_devices =
                 [this, ids = open.port_ids](size_t output,
                                             std::vector<rdm::Uid> devices) {
                   rdm_->on_devices(ids[output], std::move(devices));
                 },
             .answer_timeout = open.rdm_timeout};
  }
  const uint64_t generation = ++generation_;
  auto driver = std::make_unique<PortDriver>(
      open.shape, *std::move(port),
      [this, key = open.key, generation](absl::Status status) {
        asio::post(
            strand_, [this, key, generation, status = std::move(status)] {
              const auto it = drivers_.find(key);
              if (it == drivers_.end() || it->second.generation != generation) {
                return;  // closed already, maybe replaced by a replug's driver
              }
              CloseDevice(key);
              monitor_.OnFailed(key, status);
              Publish();
            });
      },
      std::move(hooks));
  for (size_t i = 0; i < open.port_ids.size(); ++i) {
    PortFor(open.port_ids[i])->Attach(driver.get(), i);
  }
  device_ports_[open.key] = open.port_ids;
  drivers_[open.key] = {.generation = generation, .driver = std::move(driver)};
  monitor_.OnOpened(open.key, absl::OkStatus());
}

void UsbDmxService::CloseDevice(const DeviceKey& key) {
  std::vector<uint32_t> port_ids;
  if (const auto ports = device_ports_.find(key);
      ports != device_ports_.end()) {
    port_ids = std::move(ports->second);
    device_ports_.erase(ports);
  }
  for (const uint32_t id : port_ids) PortFor(id)->Attach(nullptr, 0);
  drivers_.erase(key);
  // Now the driver reports no more devices.
  if (!rdm_) return;
  for (const uint32_t id : port_ids) rdm_->on_devices(id, {});
}

std::shared_ptr<UsbDmxService::Port> UsbDmxService::PortFor(uint32_t port_id) {
  std::shared_ptr<Port>& port = ports_[port_id];
  if (!port) port = std::make_shared<Port>(port_id);
  return port;
}

void UsbDmxService::Publish() {
  const DeviceTable& table = monitor_.table();
  if (table.version == published_version_) return;
  published_version_ = table.version;
  std::vector<Route> routes;
  size_t serial_index = 0;
  for (const DeviceEntry& device : table.devices) {
    for (const DmxPortEntry& port : device.ports) {
      if (port.universe) {
        routes.push_back({.id = device.id,
                          .universe = *port.universe,
                          .serial_index = serial_index,
                          .port = PortFor(port.port_id)});
      }
      ++serial_index;
    }
  }
  {
    const absl::MutexLock lock(mu_);
    table_ = table;
    routes_ = std::move(routes);
  }
  if (on_table_) on_table_(table);
}

std::vector<std::shared_ptr<DmxPort>> UsbDmxService::Find(
    const PortSelector& selector) const {
  std::vector<std::shared_ptr<DmxPort>> found;
  const absl::MutexLock lock(mu_);
  for (const Route& route : routes_) {
    if (route.universe != selector.universe) continue;
    if (selector.usb && route.id != *selector.usb) continue;
    if (selector.serial && route.serial_index != *selector.serial) continue;
    found.push_back(route.port);
  }
  return found;
}

DeviceTable UsbDmxService::Table() const {
  const absl::MutexLock lock(mu_);
  return table_;
}

void UsbDmxService::SendRdm(uint32_t port_id, std::vector<uint8_t> message) {
  asio::post(strand_, [this, port_id, message = std::move(message)]() mutable {
    if (const auto port = ports_.find(port_id); port != ports_.end()) {
      port->second->SendRdm(std::move(message));
    }
  });
}

}  // namespace wsc_server::usb_dmx
