#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_

#include <array>
#include <compare>
#include <cstdint>
#include <variant>

#include "absl/time/time.h"
#include "src/platform/ip_address.h"
#include "src/rdm/rdm.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {

// A port of an Art-Net gateway.
struct GatewayPort {
  Ipv4Address ip{};
  uint16_t port_address = 0;

  friend auto operator<=>(const GatewayPort&, const GatewayPort&) = default;
};

// An output of a USB DMX device, as /info/usb_dmx lists it.
struct UsbPort {
  uint32_t port_id = 0;
  usb_dmx::UsbId usb_id;

  friend auto operator<=>(const UsbPort&, const UsbPort&) = default;
};

// A port (endpoint) of a gateway at the RDMnet Broker, or the gateway itself.
struct RdmnetPort {
  rdm::Uid gateway;
  uint16_t endpoint = 0;

  friend auto operator<=>(const RdmnetPort&, const RdmnetPort&) = default;
};

// A line of RDM devices.
using RdmPort = std::variant<GatewayPort, UsbPort, RdmnetPort>;

struct RdmDevice {
  rdm::Uid uid;
  RdmPort port;
  absl::Time last_seen;  // when its port last listed it
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_
