#ifndef WSC_SERVER_TESTING_FAKE_DMX_PORTS_H_
#define WSC_SERVER_TESTING_FAKE_DMX_PORTS_H_

#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server::usb_dmx {

// Records what the adapter sends. Not thread-safe.
class FakeDmxPort final : public DmxPort {
 public:
  explicit FakeDmxPort(uint32_t id) : id_(id) {}
  [[nodiscard]] uint32_t id() const override { return id_; }
  [[nodiscard]] bool online() const override { return online_; }
  absl::Status Send(std::span<const uint8_t> slots) override {
    frames.emplace_back(slots.begin(), slots.end());
    return online_ ? absl::OkStatus() : absl::UnavailableError("offline");
  }
  void Release() override { ++releases; }

  bool online_ = true;
  std::vector<std::vector<uint8_t>> frames;
  int releases = 0;

 private:
  uint32_t id_;
};

// Ports by USB ID, SERIAL index and universe, as the test sets them.
class FakeDmxPortDirectory final : public DmxPortDirectory {
 public:
  struct Entry {
    UsbId usb;
    uint8_t serial;
    uint16_t universe;
    std::shared_ptr<FakeDmxPort> port;
  };

  [[nodiscard]] std::vector<std::shared_ptr<DmxPort>> Find(
      const PortSelector& selector) const override {
    std::vector<std::shared_ptr<DmxPort>> found;
    for (const Entry& entry : entries) {
      if (entry.universe == selector.universe &&
          (!selector.usb || entry.usb == *selector.usb) &&
          (!selector.serial || entry.serial == *selector.serial)) {
        found.push_back(entry.port);
      }
    }
    return found;
  }
  [[nodiscard]] DeviceTable Table() const override { return table; }
  void SendRdm(uint32_t port_id, std::vector<uint8_t> message) override {
    rdm.emplace_back(port_id, std::move(message));
  }

  std::vector<Entry> entries;
  DeviceTable table;
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> rdm;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_TESTING_FAKE_DMX_PORTS_H_
