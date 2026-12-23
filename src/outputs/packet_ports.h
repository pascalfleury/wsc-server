#ifndef WSC_SERVER_SRC_OUTPUTS_PACKET_PORTS_H_
#define WSC_SERVER_SRC_OUTPUTS_PACKET_PORTS_H_

#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

// The USB DMX ports that a STREAM_CHANNELS packet for DMX512 goes to
// (USB_DMX.org, Addressing); VALIDATION_FAILED for any other packet.
absl::StatusOr<usb_dmx::PortSelector> PortsOf(const wsc::Packet& packet);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_PACKET_PORTS_H_
