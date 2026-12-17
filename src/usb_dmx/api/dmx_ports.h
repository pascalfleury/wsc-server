#ifndef WSC_SERVER_SRC_USB_DMX_API_DMX_PORTS_H_
#define WSC_SERVER_SRC_USB_DMX_API_DMX_PORTS_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "absl/status/status.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server::usb_dmx {

// One DMX output line. Thread-safe: Send() may be called from any strand.
class DmxPort {
 public:
  virtual ~DmxPort() = default;
  [[nodiscard]] virtual uint32_t id() const = 0;
  // False while the device is unplugged or its driver stopped on an error.
  [[nodiscard]] virtual bool online() const = 0;
  // Hands the driver the next frame (slots 1..n, n <= 512; no START code).
  // Returns at once; the driver sends it at its own pace. Fails when the
  // port is offline (unplugged) or in error.
  virtual absl::Status Send(std::span<const uint8_t> slots) = 0;
  // Stops output until the next Send(): an Open DMX line goes quiet. A Pro
  // widget keeps repeating its last frame by itself (USB_DMX.org).
  virtual void Release() = 0;
};

// Which ports a DMX512 packet goes to (USB_DMX.org, Addressing).
struct PortSelector {
  std::optional<UsbId> usb;       // TD iface USB, addr USB
  std::optional<uint8_t> serial;  // TD iface SERIAL, addr SERIAL: n-th port
  uint16_t universe = 0;          // the packet's universe
};

class DmxPortDirectory {
 public:
  virtual ~DmxPortDirectory() = default;
  // The ports configured for the selector's universe, narrowed by its TD
  // address, whatever their state; empty when none.
  [[nodiscard]] virtual std::vector<std::shared_ptr<DmxPort>> Find(
      const PortSelector& selector) const = 0;
  [[nodiscard]] virtual DeviceTable Table() const = 0;
  // Sends an RDM GET or SET, without its start code, to a device on the port.
  // No answer comes when the port is offline or does no RDM.
  virtual void SendRdm(uint32_t port_id, std::vector<uint8_t> message) = 0;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_API_DMX_PORTS_H_
